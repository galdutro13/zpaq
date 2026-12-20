// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/reader.h"
#include "archive/io.h"
#include "archive/selection.h"
#include "platform/encoding.h"
#include "platform/time.h"
#include <charconv>
#include "common/byte_order.h"
#include <expected>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>

namespace zpaq {

// Streaming comments are optional. compressBlock supplies the segment size,
// and packStreams appends the UTC date and platform attributes on segment 1.
struct StreamMetadata {
  int size=-1;
  int64_t date=-1;
  int64_t attr=0;

  explicit StreamMetadata(std::string_view comment) {
    const char* end=comment.data()+comment.size();
    int length;
    const auto [p, ec]=std::from_chars(comment.data(), end, length);
    if (ec!=std::errc{} || length<0 || (p!=end && *p!=' ')) return;
    size=length;
    if (p==end) return;
    int64_t stamp;
    const auto [q, de]=std::from_chars(p+1, end, stamp);
    if (de!=std::errc{} || q-p!=15 || !validDate(stamp) || (q!=end && *q!=' ')) return;
    date=stamp;
    if (end-q<3 || (q[1]!='u' && q[1]!='w')) return;
    uint32_t bits;
    const auto [r, ae]=std::from_chars(q+2, end, bits);
    if (ae==std::errc{} && r==end) attr=(int64_t(bits)<<8)+q[1];
  }
};

// The caller validates a complete field or array before consuming it.
// Journal fields need not be aligned to their integer width.
template<zpaq_detail::WireWord T>
static T takeLE(std::span<const char>& bytes) {
  assert(bytes.size()>=sizeof(T));
  const T value=zpaq_detail::loadWord<T, std::endian::little>(bytes.data());
  bytes=bytes.subspan(sizeof(T));
  return value;
}

static void readFragmentTable(ArchiveState& state, const StringBuffer& os,
                              int64_t fdate, int64_t num, int64_t& data_offset) {
  assert(state.versions.size()>0);
  if (fdate>state.versions.back().lastdate) state.versions.back().lastdate=fdate;
  if (os.size()%24!=4) error("bad h block size");
  const unsigned n=(os.size()-4)/24;
  if (num<1 || num+n>0xffffffff) error("bad h fragment");
  auto bytes=os.view();
  const unsigned bsize=takeLE<uint32_t>(bytes);
  state.indexedDataSize+=bsize;
  assert(state.versions.size()>0);
  if (int64_t(state.fragments.size())>num) {
    fflush(stdout);
    fprintf(stderr,
      "Unordered fragment tables: expected >= %d found %1.0f\n",
      int(state.fragments.size()), double(num));
  }
  for (unsigned i=0; i<n; ++i) {
    if (i==0) {
      state.blocks.emplace_back(num, data_offset);
      state.blocks.back().usize=8;
      state.blocks.back().bsize=bsize;
      state.blocks.back().frags=os.size()/24;
    }
    while (int64_t(state.fragments.size())<=num+i) state.fragments.emplace_back();
    memcpy(state.fragments[num+i].sha1, bytes.data(), 20);
    bytes=bytes.subspan(20);
    assert(state.blocks.size()>0);
    const unsigned f=takeLE<uint32_t>(bytes);
    if (f>0x7fffffff) error("fragment too big");
    state.blocks.back().usize+=(state.fragments[num+i].usize=f)+4u;
  }
  data_offset+=bsize;
}

// Validate skipped records too. Only the first eight attribute bytes are
// stored, but the entire field belongs to this record.
static std::expected<void, const char*> readMetadata(std::span<const char>& bytes,
                                                    FileEntry& entry, bool selected,
                                                    bool noattributes) {
  if (bytes.size()<4) return std::unexpected("missing attr");
  const auto na=takeLE<uint32_t>(bytes);
  if (na>65535 || na>bytes.size()) return std::unexpected("attr too long");
  if (!noattributes) {
    for (unsigned i=0; i<na && i<8; ++i)
      entry.attr|=int64_t(bytes[i]&255)<<(i*8);
  }
  bytes=bytes.subspan(na);

  if (bytes.size()<4) return std::unexpected("missing ptr");
  const auto count=takeLE<uint32_t>(bytes);
  if (count>bytes.size()/4) return std::unexpected("ptr list too long");
  if (selected && count) {
    // Construct each ID once from the validated, possibly unaligned list.
    const auto ids=std::views::iota(size_t(0), size_t(count))
        | std::views::transform([data=bytes.data()](size_t i) {
            return zpaq_detail::loadWord<uint32_t, std::endian::little>(data+i*4);
          });
    entry.ptr=vector<unsigned>(std::from_range, ids);
  }
  bytes=bytes.subspan(size_t(count)*4);
  return {};
}

void readIndex(const Options& options, ArchiveState& state, const StringBuffer& os,
               int64_t fdate, bool renamed, unsigned& fileCount) {
  assert(!state.versions.empty());
  auto& version=state.versions.back();
  version.lastdate=std::max(version.lastdate, fdate);
  auto bytes=os.view();
  auto last=state.entries.end();
  enum class Order { unknown, ascending, descending, unordered };
  auto order=Order::unknown;
  while (bytes.size()>=9) {
    FileEntry entry;
    entry.date=takeLE<uint64_t>(bytes);
    if (entry.date) ++version.updates;
    else ++version.deletes;

    // At most 65535 filename bytes followed by a zero inside this block.
    const std::string_view prefix(bytes.data(), std::min<size_t>(bytes.size(), 65536));
    const size_t len=prefix.find('\0');
    if (len==std::string_view::npos) {
      error("filename too long");
      return;
    }
    // The terminator is in this block, so selection can borrow the raw name.
    // Versioned paths still need their prefix before applying the filters.
    bytes=bytes.subspan(len+1);
    string name;
    if (options.all)
      name=append_path(itos(state.versions.size()-1, options.all), string(prefix.data(), len));
    const char* selectedName=options.all ? name.c_str() : prefix.data();
#ifndef unix
    if (prefix.substr(0, len).find('\xed')!=std::string_view::npos) {
      if (!options.all) name.assign(prefix.data(), len);
      normalizeWindowsName(name);
      selectedName=name.c_str();
    }
#endif
    const bool selected=isSelected(options, selectedName, renamed);
    if (entry.date) {
      ++fileCount;
      if (auto result=readMetadata(bytes, entry, selected, options.noattributes); !result) {
        error(result.error());
        return;
      }
    }
    if (!selected) continue;
    // Construct at the final length. Growing an empty string can reserve
    // extra capacity for every path retained by the map.
    if (selectedName==prefix.data()) name=string(prefix.data(), len);
    // A renamed prefix can change key order. Only use an insertion hint
    // while the selected records in this block follow the same direction.
    if (order!=Order::unordered && last!=state.entries.end()) {
      const auto direction=name<last->first ? Order::descending : Order::ascending;
      if (order==Order::unknown) order=direction;
      else if (order!=direction) order=Order::unordered;
      if (order==Order::ascending) ++last;
      if (order==Order::descending && last!=state.entries.begin()) --last;
    }
    if (order==Order::unordered)
      state.entries.insert_or_assign(std::move(name), std::move(entry));
    else
      last=state.entries.insert_or_assign(last, std::move(name), std::move(entry));
  }
}

// Read arc up to -date into fragments, entries, versions. Return place to
// append. If errors is not NULL then set it to number of errors found.
int64_t readArchive(const Options& options, ArchiveState& state,
                    const char* arc, int* errors, InputKey* key) {
  if (errors) *errors=0;
  state.declaredDataSize=state.indexedDataSize=0;
  assert(state.versions.size()==1);
  unsigned fileCount=0;  // count

  // Open archive
  InputArchive in(arc, options.password);
  if (!in.isopen()) {
    if (options.command!='a') {
      fflush(stdout);
      printUTF8(arc, stderr);
      fprintf(stderr, " not found.\n");
      if (errors) ++*errors;
    }
    return 0;
  }
  printUTF8(arc);
  if (options.version==DEFAULT_VERSION) printf(": ");
  else printf(" -until %1.0f: ", options.version+0.0);
  fflush(stdout);

  // Test password
  {
    char s[4]={0};
    const int nr=in.readField(s, 4);
    if (nr>0 && memcmp(s, "7kSt", 4) && (memcmp(s, "zPQ", 3) || s[3]<1))
      error("password incorrect");
    in.seek(-nr, SEEK_CUR);
  }

  // Scan archive contents
  string lastfile=options.archive; // last named file in streaming format
  if (lastfile.size()>5 && lastfile.ends_with(".zpaq"))
    lastfile.resize(lastfile.size()-5);
  int64_t block_offset=32*(options.password!=0);  // start of last block of any type
  int64_t data_offset=block_offset;    // start of last block of d fragments
  bool found_data=false;   // exit if nothing found
  bool first=true;         // first segment in archive?
  StringBuffer os(32832);  // decompressed block
  const bool renamed=options.command=='l' || options.command=='a';

  // Detect archive format and read the filenames, fragment sizes,
  // and hashes. In JIDAC format, these are in the index blocks, allowing
  // data to be skipped. Otherwise the whole archive is scanned to get
  // this information from the segment headers and trailers.
  bool done=false;
  while (!done) {
    libzpaq::Decompresser d;
    try {
      d.setInput(&in);
      double mem=0;
      while (d.findBlock(&mem)) {
        found_data=true;

        // Read the segments in the current block
        StringWriter filename, comment;
        int segs=0;  // segments in block
        bool skip=false;  // skip decompression?
        while (d.findFilename(&filename)) {
          if (filename.s.size()) {
            for (unsigned i=0; i<filename.s.size(); ++i)
              if (filename.s[i]=='\\') filename.s[i]='/';
            lastfile=filename.s.c_str();
#ifndef unix
            normalizeWindowsName(lastfile);
#endif
          }
          comment.s="";
          d.readComment(&comment);

          // Test for JIDAC format. Filename is jDC<fdate>[cdhi]<num>
          // and comment ends with " jDC\x01". Skip d (data) blocks.
          if (comment.s.ends_with("jDC\x01")) {
            if (filename.s.size()!=28 || !filename.s.starts_with("jDC"))
              error("bad journaling block name");
            if (skip) error("mixed journaling and streaming block");

            // Read uncompressed size from comment
            int64_t usize=0;
            unsigned i;
            for (i=0; i<comment.s.size() && isdigit(comment.s[i]); ++i) {
              usize=usize*10+comment.s[i]-'0';
              if (usize>0xffffffff) error("journaling block too big");
            }

            // Read the date and number in the filename
            int64_t fdate=0, num=0;
            for (i=3; i<17 && isdigit(filename.s[i]); ++i)
              fdate=fdate*10+filename.s[i]-'0';
            if (i!=17 || fdate<19000000000000LL || fdate>=30000000000000LL)
              error("bad date");
            for (i=18; i<28 && isdigit(filename.s[i]); ++i)
              num=num*10+filename.s[i]-'0';
            if (i!=28 || num>0xffffffff) error("bad fragment");

            // Decompress the block.
            os.resize(0);
            os.setLimit(usize);
            d.setOutput(&os);
            libzpaq::SHA1 sha1;
            d.setSHA1(&sha1);
            if (strchr("chi", filename.s[17])) {
              if (mem>1.5e9) error("index block requires too much memory");
              d.decompress();
              char sha1result[21]={0};
              d.readSegmentEnd(sha1result);
              if ((int64_t)os.size()!=usize) error("bad block size");
              if (usize!=int64_t(sha1.usize())) error("bad checksum size");
              if (sha1result[0] && memcmp(sha1result+1, sha1.result(), 20))
                error("bad checksum");
            }
            else
              d.readSegmentEnd();

            // Transaction header (type c).
            // If in the future then stop here, else read 8 byte data size
            // from input and jump over it.
            if (filename.s[17]=='c') {
              if (os.size()<8) error("c block too small");
              data_offset=in.tell()+1-d.buffered();
              auto bytes=os.view();
              const int64_t jmp=takeLE<uint64_t>(bytes);
              if (jmp<0) printf("Incomplete transaction ignored\n");
              if (jmp<0
                  || (options.version<19000000000000LL && int64_t(state.versions.size())>options.version)
                  || (options.version>=19000000000000LL && options.version<fdate)) {
                done=true;  // roll back to here
                goto endblock;
              }
              else {
                state.declaredDataSize+=jmp;
                if (jmp) in.seek(data_offset+jmp, SEEK_SET);
                state.versions.emplace_back();
                state.versions.back().firstFragment=state.fragments.size();
                state.versions.back().offset=block_offset;
                state.versions.back().data_offset=data_offset;
                state.versions.back().date=state.versions.back().lastdate=fdate;
                state.versions.back().csize=jmp;
                if (options.all) {
                  string fn=itos(state.versions.size()-1, options.all)+"/";
                  if (renamed) fn=renamePath(options, fn);
                  if (isSelected(options, fn.c_str(), false))
                    state.entries[fn].date=fdate;
                }
                if (jmp) goto endblock;
              }
            }

            // Fragment table (type h).
            // Contents is bsize[4] (sha1[20] usize[4])... for fragment N...
            // where bsize is the compressed block size.
            // Store in fragments[].{sha1,usize}. Set fragments[].csize to block offset
            // assuming N in ascending order.
            else if (filename.s[17]=='h') {
              readFragmentTable(state, os, fdate, num, data_offset);
            }

            // Index (type i)
            // Contents is: 0[8] filename 0 (deletion)
            // or:       date[8] filename 0 na[4] attr[na] ni[4] ptr[ni][4]
            // Read into FileEntry
            else if (filename.s[17]=='i') {
              readIndex(options, state, os, fdate, renamed, fileCount);
            }  // end if 'i'
            else {
              printf("Skipping %s %s\n",
                  filename.s.c_str(), comment.s.c_str());
              error("Unexpected journaling block");
            }
          }  // end if journaling

          // Streaming format
          else {

            // If previous version does not exist, start a new one
            if (state.versions.size()==1) {
              if (options.version<1) {
                done=true;
                goto endblock;
              }
              state.versions.emplace_back();
              state.versions.back().firstFragment=state.fragments.size();
              state.versions.back().offset=block_offset;
              state.versions.back().csize=-1;
            }

            char sha1result[21]={0};
            d.readSegmentEnd(sha1result);
            skip=true;
            string fn=lastfile;
            const StreamMetadata metadata(comment.s);
            if (options.all) fn=append_path(itos(state.versions.size()-1, options.all), fn);
            if (isSelected(options, fn.c_str(), renamed)) {
              FileEntry& dtr=state.entries[fn];
              if (filename.s.size()>0 || first) {
                ++fileCount;
                dtr.date=metadata.date;
                dtr.attr=options.noattributes ? 0 : metadata.attr;
                dtr.ptr.resize(0);
                ++state.versions.back().updates;
              }
              dtr.ptr.push_back(state.fragments.size());
            }
            assert(state.versions.size()>0);
            if (segs==0 || state.blocks.size()==0)
              state.blocks.emplace_back(state.fragments.size(), block_offset);
            assert(state.blocks.size()>0);
            state.fragments.emplace_back(sha1result+1, metadata.size);
          }  // end else streaming
          ++segs;
          filename.s="";
          first=false;
        }  // end while findFilename
        if (!done) block_offset=in.tell()-d.buffered();
      }  // end while findBlock
      done=true;
    }  // end try
    catch (std::exception& e) {
      in.seek(-d.buffered(), SEEK_CUR);
      fflush(stdout);
      fprintf(stderr, "Skipping block at %1.0f: %s\n", double(block_offset),
              e.what());
      if (errors) ++*errors;
    }
endblock:;
  }  // end while !done
  if (in.tell()>32*(options.password!=0) && !found_data)
    error("archive contains no data");
  printf("%d versions, %u files, %u fragments, %1.6f MB\n",
      int(state.versions.size()-1), fileCount, unsigned(state.fragments.size())-1,
      block_offset/1000000.0);

  // Calculate file sizes
  for (FileMap::iterator p=state.entries.begin(); p!=state.entries.end(); ++p) {
    for (unsigned i=0; i<p->second.ptr.size(); ++i) {
      unsigned j=p->second.ptr[i];
      if (j>0 && j<state.fragments.size() && p->second.size>=0) {
        if (state.fragments[j].usize>=0) p->second.size+=state.fragments[j].usize;
        else p->second.size=-1;  // unknown size
      }
    }
  }
  if (key) *key=std::move(in).releaseKey();
  return block_offset;
}

}  // namespace zpaq
