// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/operations.h"
#include "archive/reader.h"
#include "archive/selection.h"
#include "archive/deduplication.h"
#include "platform/encoding.h"
#include "archive/io.h"
#include "archive/journal.h"
#include "archive/packing.h"
#include "archive/compress_jobs.h"
#include "platform/time.h"

namespace zpaq {

// Sort by sortkey, then by full path
static bool compareFilename(FileMap::iterator ap, FileMap::iterator bp) {
  if (ap->second.data!=bp->second.data)
    return ap->second.data<bp->second.data;
  return ap->first<bp->first;
}

// For writing to two archives at once
struct WriterPair: public libzpaq::Writer {
  OutputArchive *a, *b;
  void put(int c) {
    if (a) a->put(c);
    if (b) b->put(c);
  }
  void write(const char* buf, int n) {
    if (a) a->write(buf, n);
    if (b) b->write(buf, n);
  }
  WriterPair(): a(0), b(0) {}
};

static void configureCompression(Options& options, const ArchiveState& state, Update& update) {
  // Set method
  if (options.method=="") options.method="1";
  if (options.method.size()==1) {  // set default block size
    if (options.method[0]>='2' && options.method[0]<='9') options.method+="6";
    else options.method+="4";
  }
  if (strchr("0123456789xs", options.method[0])==0)
    error("-method must begin with 0..5, x, s");
  assert(options.method.size()>=2);
  if (options.method[0]=='s' && options.index) error("cannot index in streaming mode");

  // Set block and fragment sizes
  if (options.fragment<0) options.fragment=0;
  const int log_blocksize=20+atoi(options.method.c_str()+1);
  if (log_blocksize<20 || log_blocksize>31) error("blocksize must be 0..11");
  update.blocksize=(1u<<log_blocksize)-4096;
  update.maxFragment=options.fragment>19 || (8128u<<options.fragment)>update.blocksize-12
      ? update.blocksize-12 : 8128u<<options.fragment;
  update.minFragment=options.fragment>25 || (64u<<options.fragment)>update.maxFragment
      ? update.maxFragment : 64u<<options.fragment;

  // Don't mix streaming and journaling
  for (unsigned i=0; i<state.blocks.size(); ++i) {
    if (options.method[0]=='s') {
      if (state.blocks[i].usize>=0)
        error("cannot update journaling archive in streaming format");
    }
    else if (state.blocks[i].usize<0)
      error("cannot update streaming archive in journaling format");
  }

}

static void selectChanges(const Options& options, ArchiveState& state, Update& update) {
  // Make list of files to add or delete
  for (unsigned i=0; i<options.files.size(); ++i)
    scanDirectory(options, state.external, options.files[i].c_str());

  // Sort the files to be added by filename extension and decreasing size
  for (FileMap::iterator p=state.external.begin(); p!=state.external.end(); ++p) {
    FileMap::iterator a=state.entries.find(renamePath(options, p->first));
    if (a!=state.entries.end()) a->second.data=1;  // keep
    if (p->second.date && p->first!="" && p->first[p->first.size()-1]!='/'
        && (options.force || a==state.entries.end()
            || p->second.date!=a->second.date
            || p->second.size!=a->second.size)) {
      update.total_size+=p->second.size;

      // Key by first 5 bytes of filename extension, case insensitive
      int sp=0;  // sortkey byte position
      for (string::const_iterator q=p->first.begin(); q!=p->first.end(); ++q){
        uint64_t c=*q&255;
        if (c>='A' && c<='Z') c+='a'-'A';
        if (c=='/') sp=0, p->second.data=0;
        else if (c=='.') sp=8, p->second.data=0;
        else if (sp>3) p->second.data+=c<<(--sp*8);
      }

      // Key by descending size rounded to 16K
      int64_t s=p->second.size>>14;
      if (s>=(1<<24)) s=(1<<24)-1;
      p->second.data+=(1<<24)-s-1;
      update.candidates.push_back(p);
    }
  }
  std::sort(update.candidates.begin(), update.candidates.end(), compareFilename);
}

// Write the fragment tables and index before committing the transaction.
static int writeIndex(const Options& options, ArchiveState& state, Update& update,
                      const vector<int>& compressedSizes, WriterPair& wp) {
  StringBuffer is;
  assert(update.blocklist.size()==compressedSizes.size());
  update.blocklist.push_back(state.fragments.size());
  for (unsigned i=0; i<compressedSizes.size(); ++i) {
    if (update.blocklist[i]<update.blocklist[i+1]) {
      puti(is, compressedSizes[i], 4);  // compressed size of block
      for (unsigned j=update.blocklist[i]; j<update.blocklist[i+1]; ++j) {
        is.write((const char*)state.fragments[j].sha1, 20);
        puti(is, state.fragments[j].usize, 4);
      }
      libzpaq::compressBlock(&is, &wp, "0",
          ("jDC"+itos(options.date, 14)+"h"+itos(update.blocklist[i], 10)).c_str(),
          "jDC\x01");
      is.resize(0);
    }
  }

  // Delete from archive
  int dtcount=0;  // index block header name
  int removed=0;  // count
  for (FileMap::iterator p=state.entries.begin(); p!=state.entries.end(); ++p) {
    if (p->second.date && !p->second.data) {
      puti(is, 0, 8);
      is.write(p->first.c_str(), strlen(p->first.c_str()));
      is.put(0);
      if (options.summary<=0) {
        printf("- ");
        printUTF8(p->first.c_str());
        printf("\n");
      }
      ++removed;
      if (is.size()>16000) {
        libzpaq::compressBlock(&is, &wp, "1",
            ("jDC"+itos(options.date)+"i"+itos(++dtcount, 10)).c_str(), "jDC\x01");
        is.resize(0);
      }
    }
  }

  // Append compressed index to archive
  int added=0;  // count
  for (FileMap::iterator p=state.external.begin();; ++p) {
    if (p!=state.external.end()) {
      string filename=renamePath(options, p->first);
      FileMap::iterator a=state.entries.find(filename);
      if (p->second.date && (a==state.entries.end() // new file
         || a->second.date!=p->second.date  // date change
         || (a->second.attr && a->second.attr!=p->second.attr)  // attr ch.
         || a->second.size!=p->second.size  // size change
         || (p->second.data && a->second.ptr!=p->second.ptr))) { // content
        if (options.summary<=0 && p->second.data==0) {  // not compressed?
          if (a==state.entries.end() || a->second.date==0) printf("+ ");
          else printf("# ");
          printUTF8(p->first.c_str());
          if (filename!=p->first) {
            printf(" -> ");
            printUTF8(filename.c_str());
          }
          printf("\n");
        }
        ++added;
        if (a==state.entries.end() || p->second.data) a=p;  // use new frag pointers
        appendEntry(is, filename, p->second, a->second.ptr);
      }
    }
    if (is.size()>16000 || (is.size()>0 && p==state.external.end())) {
      libzpaq::compressBlock(&is, &wp, "1",
          ("jDC"+itos(options.date)+"i"+itos(++dtcount, 10)).c_str(), "jDC\x01");
      is.resize(0);
    }
    if (p==state.external.end()) break;
  }
  printf("%d +added, %d -removed.\n", added, removed);
  assert(is.size()==0);
  return added+removed;
}

// Add or delete files from archive. Return 1 if error else 0.
int add(Options& options) {
  ArchiveState state;

  Update update;
  // Read archive or index into fragments, entries, versions.
  const bool archive_exists=exists(subpart(options.archive, 1).c_str());
  string arcname=options.archive;  // input archive name
  if (options.index) arcname=options.index;
  int64_t header_pos=0;
  if (exists(subpart(arcname, 1).c_str()))
    header_pos=readArchive(options, state, arcname.c_str(), &update.errors);

  // Set arcname, offset, header_pos, and salt to open out archive
  arcname=options.archive;  // output file name
  int64_t offset=0;  // total size of existing parts
  char salt[32]={0};  // encryption salt
  if (options.password) libzpaq::random(salt, 32);

  // Remote archive
  if (options.index) {
    if (state.declaredDataSize>0) error("index is a regular archive");
    if (options.version!=DEFAULT_VERSION) error("cannot truncate with an index");
    offset=header_pos+state.indexedDataSize;
    header_pos=32*(options.password && offset==0);
    arcname=subpart(options.archive, state.versions.size());
    if (exists(arcname.c_str())) {
      printUTF8(arcname.c_str(), stderr);
      fprintf(stderr, ": archive exists\n");
      error("archive exists");
    }
    if (options.password) {  // derive archive salt from index
      FP fp=fopen(options.index, RB);
      if (fp!=FPNULL) {
        if (fread(salt, 1, 32, fp)!=32) error("cannot read salt from index");
        salt[0]^='7'^'z';
        fclose(fp);
      }
    }
  }

  // Local single or multi-part archive
  else {
    int parts=0;  // number of existing parts in multipart
    string part0=subpart(options.archive, 0);
    if (part0!=options.archive) {  // multi-part?
      for (int i=1;; ++i) {
        string partname=subpart(options.archive, i);
        if (partname==part0) error("too many archive parts");
        FP fp=fopen(partname.c_str(), RB);
        if (fp==FPNULL) break;
        ++parts;
        fseeko(fp, 0, SEEK_END);
        offset+=ftello(fp);
        fclose(fp);
      }
      header_pos=32*(options.password && parts==0);
      arcname=subpart(options.archive, parts+1);
      if (exists(arcname.c_str())) error("part exists");
    }

    // Get salt from first part if it exists
    if (options.password) {
      FP fp=fopen(subpart(options.archive, 1).c_str(), RB);
      if (fp==FPNULL) {
        if (header_pos>32) error("archive first part not found");
        header_pos=32;
      }
      else {
        if (fread(salt, 1, 32, fp)!=32) error("cannot read salt");
        fclose(fp);
      }
    }
  }
  if (exists(arcname.c_str())) printf("Updating ");
  else printf("Creating ");
  printUTF8(arcname.c_str());
  printf(" at offset %1.0f + %1.0f\n", double(header_pos), double(offset));

  configureCompression(options, state, update);
  selectChanges(options, state, update);

  // Test for reliable access to archive
  if (archive_exists!=exists(subpart(options.archive, 1).c_str()))
    error("archive access is intermittent");

  // Open output
  OutputArchive out(arcname.c_str(), options.password, salt, offset);
  out.seek(header_pos, SEEK_SET);

  // Start compress and write jobs
  vector<ThreadID> tid(options.threads*2-1);
  ThreadID wid;
  CompressJob job(options.threads, tid.size(), &out);
  printf(
      "Adding %1.6f MB in %d files -method %s -threads %d at %s.\n",
      update.total_size/1000000.0, int(update.candidates.size()), options.method.c_str(), options.threads,
      dateToString(options.date).c_str());
  for (unsigned i=0; i<tid.size(); ++i) run(tid[i], compressThread, &job);
  run(wid, writeThread, &job);

  if (options.method[0]=='s') {
    packStreams(options, update, job);
    for (unsigned i=0; i<tid.size(); ++i) join(tid[i]);
    join(wid);

    // Done
    const int64_t outsize=out.tell();
    printf("%1.0f + (%1.0f -> %1.0f) = %1.0f\n",
        double(header_pos),
        double(update.total_size),
        double(outsize-header_pos),
        double(outsize));
    out.close();
    return update.errors>0;
  }  // end if streaming

  // Adjust date to maintain sequential order
  if (state.versions.size() && state.versions.back().lastdate>=options.date) {
    const int64_t newdate=decimal_time(unix_time(state.versions.back().lastdate)+1);
    fflush(stdout);
    fprintf(stderr, "Warning: adjusting date from %s to %s\n",
      dateToString(options.date).c_str(), dateToString(newdate).c_str());
    assert(newdate>options.date);
    options.date=newdate;
  }

  // Build htinv for fast lookups of sha1 in fragments
  FragmentIndex htinv(state.fragments, state.fragments.size()+(update.total_size>>(10+options.fragment))+update.candidates.size());
  const unsigned htsize=state.fragments.size();  // fragments at start of update

  // reserve space for the header block
  writeJidacHeader(&out, options.date, -1, htsize);
  const int64_t header_end=out.tell();

  packFragments(options, state, update, htinv, job);
  for (unsigned i=0; i<tid.size(); ++i) join(tid[i]);
  join(wid);

  // Open index
  salt[0]^='7'^'z';
  OutputArchive outi(options.index ? options.index : "", options.password, salt, 0);
  WriterPair wp;
  wp.a=&out;
  if (options.index) wp.b=&outi;
  writeJidacHeader(&outi, options.date, 0, htsize);

  int64_t cdatasize=out.tell()-header_end;
  const int changes=writeIndex(options, state, update, job.csize, wp);

  // Back up and write the header
  outi.close();
  int64_t archive_end=out.tell();
  out.seek(header_pos, SEEK_SET);
  writeJidacHeader(&out, options.date, cdatasize, htsize);
  out.seek(0, SEEK_END);
  int64_t archive_size=out.tell();
  out.close();

  // Truncate empty update from archive (if not indexed)
  if (!options.index) {
    if (changes==0 && archive_end-header_pos==104) // no update
      archive_end=header_pos;
    if (archive_end<archive_size) {
      if (archive_end>0) {
        printf("truncating archive from %1.0f to %1.0f\n",
            double(archive_size), double(archive_end));
        if (truncate(arcname.c_str(), archive_end)) printerr(options.archive.c_str());
      }
      else if (archive_end==0) {
        if (delete_file(arcname.c_str())) {
          printf("deleted ");
          printUTF8(arcname.c_str());
          printf("\n");
        }
      }
    }
  }
  fflush(stdout);
  fprintf(stderr, "\n%1.6f + (%1.6f -> %1.6f -> %1.6f) = %1.6f MB\n",
      header_pos/1000000.0, update.total_size/1000000.0, update.dedupesize/1000000.0,
      (archive_end-header_pos)/1000000.0, archive_end/1000000.0);
  return update.errors>0;
}

}  // namespace zpaq
