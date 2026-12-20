// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/operations.h"
#include "archive/reader.h"
#include "archive/selection.h"
#include "archive/deduplication.h"
#include "platform/encoding.h"
#include "archive/io.h"
#include "archive/repack.h"
#include "archive/extract_jobs.h"
#include <exception>
#include <filesystem>
#include <set>
#include <unordered_set>
#ifdef __APPLE__
#include "platform/mac_filename.h"
#endif

namespace zpaq {

// Streaming output destination
struct OutputFile: public libzpaq::Writer {
  FP f;
  void put(int c) override {
    char ch=c;
    write(&ch, 1);
  }
  void write(const char* buf, int n) override {
    if (f!=FPNULL && (fwrite(buf, 1, n, f)!=size_t(n) || writeFailed(f)))
      error("streaming write failed");
  }
  OutputFile(FP out=FPNULL): f(out) {}
};

static void validateBlocks(const vector<Block>& blocks, size_t fragmentCount) {
  for (unsigned i=0; i<blocks.size(); ++i) {
    if (blocks[i].bsize<0) error("negative block size");
    if (blocks[i].start<1) error("block starts at fragment 0");
    if (blocks[i].start>=fragmentCount) error("block start too high");
    if (i>0 && blocks[i].start<blocks[i-1].start) error("unordered frags");
    if (i>0 && blocks[i].start==blocks[i-1].start) error("empty block");
    if (i>0 && blocks[i].offset<blocks[i-1].offset+blocks[i-1].bsize)
      error("unordered blocks");
    if (i>0 && blocks[i-1].offset+blocks[i-1].bsize>blocks[i].offset)
      error("overlapping blocks");
  }
}

struct Selection {
  int files=0;
  int readers=0;         // indexed blocks, capped at the requested thread count
  bool streaming=false;
};

// A mutex serializes individual writes but cannot make two independent
// fragment counters describe the same file. Resolve conflicts before even
// applying metadata to an existing destination.
static void checkOutputs(const Options& options, const FileMap& entries) {
  namespace fs=std::filesystem;
  std::unordered_set<fs::path::string_type> names;
#ifdef unix
  std::set<std::pair<dev_t, ino_t>> existing;
#endif
  fs::path lastParent, resolved;
#ifdef __APPLE__
  bool insensitive=false;
#endif
  for (const auto& [name, entry] : entries) {
    if (!entry.date || name.empty() || name.ends_with('/')) continue;
    const string fn=renamePath(options, name);
#ifdef unix
    const fs::path path(fn);
    struct stat sb;
    if (options.force && stat(fn.c_str(), &sb)==0 &&
        !existing.emplace(sb.st_dev, sb.st_ino).second)
      error("multiple files have the same extraction destination");
#else
    const fs::path path(utow(fn.c_str()));
#endif
    const auto parent=path.has_parent_path() ? path.parent_path() : fs::path(".");
    if (parent!=lastParent) {
      lastParent=parent;
      std::error_code ec;
      resolved=fs::weakly_canonical(fs::absolute(parent), ec);
      if (ec) resolved=fs::absolute(parent).lexically_normal();
#if defined(__APPLE__) && defined(_PC_CASE_SENSITIVE)
      auto volume=resolved;
      long sensitive;
      while ((sensitive=pathconf(volume.c_str(), _PC_CASE_SENSITIVE))<0
             && volume!=volume.root_path())
        volume=volume.parent_path();
      insensitive=sensitive==0;
#endif
    }
    auto key=(resolved/path.filename()).native();
#ifdef __APPLE__
    normalizeDestination(key, insensitive);
#elif !defined(unix)
    CharLowerBuffW(key.data(), DWORD(key.size()));
#endif
    if (!names.insert(std::move(key)).second)
      error("multiple files have the same extraction destination");
  }
}

static Selection selectFiles(ExtractJob& job) {
  const Options& options=job.options;
  ArchiveState& state=job.state;
  // Label files to extract with data=0.
  // Skip existing output files. If force then skip only if equal
  // and set date and attributes.
  Selection selected;
  int skipped=0;
  for (FileMap::iterator p=state.entries.begin(); p!=state.entries.end(); ++p) {
    p->second.data=-1;  // skip
    if (p->second.date && p->first!="") {
      const string fn=renamePath(options, p->first);
      const bool isdir=p->first[p->first.size()-1]=='/';
      if (!options.repack && !options.dotest && options.force && !isdir && equalFile(state.fragments, p, fn.c_str())) {
        if (options.summary<=0) {  // identical
          printf("= ");
          printUTF8(fn.c_str());
          printf("\n");
        }
        close(fn.c_str(), p->second.date, p->second.attr);
        ++skipped;
      }
      else if (!options.repack && !options.dotest && !options.force &&
               (isdir ? directoryExists(fn) : exists(fn))) {
        if (options.summary<=0) {
          printf("? ");
          printUTF8(fn.c_str());
          printf("\n");
        }
        ++skipped;
      }
      else if (isdir)  // update directories later
        p->second.data=0;
      else if (state.blocks.size()>0) {  // files to decompress
        p->second.data=0;
        unsigned lo=0, hi=state.blocks.size()-1;  // block indexes for binary search
        for (unsigned i=0; p->second.data>=0 && i<p->second.ptr.size(); ++i) {
          unsigned j=p->second.ptr[i];  // fragment index
          if (j==0 || j>=state.fragments.size() || state.fragments[j].usize<-1) {
            fflush(stdout);
            printUTF8(p->first.c_str(), stderr);
            fprintf(stderr, ": bad frag IDs, skipping...\n");
            p->second.data=-1;  // skip
            continue;
          }
          assert(j>0 && j<state.fragments.size());
          if (lo!=hi || lo>=state.blocks.size() || j<state.blocks[lo].start
              || (lo+1<state.blocks.size() && j>=state.blocks[lo+1].start)) {
            lo=0;  // find block with fragment j by binary search
            hi=state.blocks.size()-1;
            while (lo<hi) {
              unsigned mid=(lo+hi+1)/2;
              assert(mid>lo);
              assert(mid<=hi);
              if (j<state.blocks[mid].start) hi=mid-1;
              else (lo=mid);
            }
          }
          assert(lo==hi);
          assert(lo>=0 && lo<state.blocks.size());
          assert(j>=state.blocks[lo].start);
          assert(lo+1==state.blocks.size() || j<state.blocks[lo+1].start);
          Block& block=state.blocks[lo];
          if (block.size==0) {
            if (block.usize<0) selected.streaming=true;
            else if (selected.readers<options.threads) ++selected.readers;
          }
          block.size=std::max(block.size, j-block.start+1);
          if (block.files.empty() || block.files.back()!=p)
            block.files.push_back(p);
        }
        ++selected.files;
        job.total_size+=p->second.size;
      }
    }  // end if selected
  }  // end for
  if (!options.force && skipped>0)
    printf("%d ?existing files skipped (-force overwrites).\n", skipped);
  if (options.force && skipped>0)
    printf("%d =identical files skipped.\n", skipped);

  return selected;
}

static void extractStreams(ExtractJob& job, InputArchive& in) {
  const Options& options=job.options;
  ArchiveState& state=job.state;
  unsigned segments=0;  // count
  if (in.isopen()) {
    FileHandle outf;
    FileMap::iterator dtptr=state.entries.end();
    auto finish=[&] {
      if (outf && dtptr!=state.entries.end()) {
        const string name=renamePath(options, dtptr->first);
        FileEntry& entry=dtptr->second;
        const bool complete=size_t(entry.data)==entry.ptr.size();
        if (!close(name.c_str(), complete ? entry.date : 0,
                   complete ? entry.attr : 0, outf.release())) {
          printerr(name.c_str());
          if (entry.data>0) --entry.data;
        }
      }
      dtptr=state.entries.end();
    };
    for (unsigned i=0; i<state.blocks.size(); ++i) {
      if (state.blocks[i].usize<0 && state.blocks[i].size>0) {
        Block& b=state.blocks[i];
        try {
          in.seek(b.offset, SEEK_SET);
          libzpaq::Decompresser d;
          d.setInput(&in);
          if (!d.findBlock()) error("block not found");
          StringWriter filename;
          for (unsigned j=0; j<b.size; ++j) {
            if (!d.findFilename(&filename)) error("segment not found");
            d.readComment();

            // Start of new output file
            if (filename.s!="" || segments==0) {
              unsigned k;
              for (k=0; k<b.files.size(); ++k) {  // find in entries
                if (b.files[k]->second.ptr.size()>0
                    && b.files[k]->second.ptr[0]==b.start+j
                    && b.files[k]->second.date!=0
                    && b.files[k]->second.data==0)
                  break;
              }
              finish();
              if (k<b.files.size()) {  // found new file
                string outname=renamePath(options, b.files[k]->first);
                dtptr=b.files[k];
                {
                  std::lock_guard<std::mutex> guard(job.mutex);
                  if (options.summary<=0) {
                    printf("> ");
                    printUTF8(outname.c_str());
                    printf("\n");
                  }
                  if (!options.dotest && makepath(outname)) {
                    outf.open(outname.c_str(), WB);
                    if (!outf) printerr(outname.c_str());
                  }
                }
              }
            }

            // Decompress segment
            libzpaq::SHA1 sha1;
            d.setSHA1(&sha1);
            OutputFile o(outf.get());
            d.setOutput(&o);
            d.decompress();

            // Verify checksum
            char sha1result[21];
            d.readSegmentEnd(sha1result);
            if (sha1result[0]==1) {
              if (memcmp(sha1result+1, sha1.result(), 20)!=0)
                error("checksum failed");
            }
            else if (sha1result[0]!=0)
              error("unknown checksum type");
            ++b.extracted;
            if (dtptr!=state.entries.end() && (options.dotest || outf))
              ++dtptr->second.data;
            filename.s="";
            ++segments;
          }
        }
        catch(const std::exception& e) {
          finish();
          std::lock_guard<std::mutex> guard(job.mutex);
          printf("Skipping block: %s\n", e.what());
        }
      }
    }
    finish();
  }
  if (segments>0) printf("%u streaming segments extracted\n", segments);
}

// Extract files from archive. If force is true then overwrite
// existing files and set the dates and attributes of existing directories.
// Otherwise create only new files and directories. Return 1 if error else 0.
int extract(const Options& options) {
  ArchiveState state;

  if (options.index) checkDestination(options.archive, options.index);
  if (options.repack) checkDestination(options.archive, options.repack);
  // Verification always uses the decompressor, even with an output option.
  if (!options.dotest && options.repack && options.all) return copyArchive(options);

  // Read archive
  InputKey key;
  int readErrors=0;
  const int64_t sz=readArchive(options, state, options.archive.c_str(), &readErrors, &key);
  if (sz<1) error("archive not found");
  if (state.indexOnly()) error("index does not contain the archived data");
  validateBlocks(state.blocks, state.fragments.size());
  if (!options.dotest && readErrors && (options.index || options.repack))
    error("cannot create output from an incomplete index");
  if (!options.dotest && options.index) return createIndex(options, state, sz);

  ExtractJob job(options, state);
  if (!options.repack && !options.dotest) checkOutputs(options, state.entries);
  const Selection selected=selectFiles(job);
  if (!options.dotest && options.repack) return repackSelected(options, state, sz);

  // Decompress archive in parallel
  printf("Extracting %1.6f MB in %d files -threads %d\n",
      job.total_size/1000000.0, selected.files, options.threads);
  // Streaming needs a sequential reader. Otherwise the caller can process
  // one share of the indexed work instead of opening an idle extra reader.
  const bool useCaller=!selected.streaming && selected.readers>0;
  const int background=useCaller ? selected.readers-1 : selected.readers;
  std::exception_ptr workerError;
  ThreadGroup workers(background);
  for (int i=0; i<background; ++i)
    workers.start([&job, &key, &workerError] {
      try {
        decompressThread(job, key);
      }
      catch (...) {
        std::lock_guard<std::mutex> guard(job.mutex);
        if (!workerError) workerError=std::current_exception();
      }
    });
  if (selected.streaming) {
    InputArchive in(options.archive.c_str(), options.password, &key);
    extractStreams(job, in);
  }
  else if (useCaller) decompressThread(job, key);
  workers.join();
  if (workerError) std::rethrow_exception(workerError);

  // A worker that ran out of memory may have returned the last block
  // after its peers exited. Use any unstarted readers for bounded retries.
  while (selected.readers && job.job<options.threads &&
         std::ranges::any_of(state.blocks, &Block::ready))
    decompressThread(job, key);

  // Create empty directories and set file dates and attributes
  bool directoryError=false;
  if (!options.dotest) {
    for (FileMap::reverse_iterator p=state.entries.rbegin(); p!=state.entries.rend(); ++p) {
      if (p->second.data>=0 && p->second.date && p->first!="") {
        string s=renamePath(options, p->first);
        if (p->first[p->first.size()-1]=='/') {
          if (!makepath(s, p->second.date, p->second.attr)) directoryError=true;
        }
        else if (size_t(p->second.data)==p->second.ptr.size() &&
                 (p->second.attr&0x1ff)=='w'+256)  // read-only?
          close(s.c_str(), 0, p->second.attr);
      }
    }
  }

  // Report failed extractions
  unsigned extracted=0, errors=0;
  for (FileMap::iterator p=state.entries.begin(); p!=state.entries.end(); ++p) {
    string fn=renamePath(options, p->first);
    if (p->second.data>=0 && p->second.date
        && fn!="" && fn[fn.size()-1]!='/') {
      ++extracted;
      if (p->second.ptr.size()!=unsigned(p->second.data)) {
        fflush(stdout);
        if (++errors==1)
          fprintf(stderr,
          "\nFailed (extracted/total fragments, file):\n");
        fprintf(stderr, "%u/%u ",
                int(p->second.data), int(p->second.ptr.size()));
        printUTF8(fn.c_str(), stderr);
        fprintf(stderr, "\n");
      }
    }
  }
  if (errors>0) {
    fflush(stdout);
    fprintf(stderr,
        "\nExtracted %u of %u files OK (%u errors)"
        " using %1.3f MB x %d threads\n",
        extracted-errors, extracted, errors, job.maxMemory/1000000,
        options.threads);
  }
  return errors>0 || readErrors>0 || directoryError;
}

}  // namespace zpaq
