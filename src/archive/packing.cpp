// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/packing.h"
#include "archive/journal.h"
#include "archive/compress_jobs.h"
#include "archive/deduplication.h"
#include "archive/io.h"
#include "archive/selection.h"
#include "archive/progress.h"
#include "platform/encoding.h"
#include <algorithm>
#include <array>
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SCAN)
#include "archive/fragment_input.h"
#endif
#include <span>
#include <optional>

namespace zpaq {

// A zero read may mean an I/O failure. Also reject a short input when the
// platform reports no error flag (or a file changed during the scan).
static bool completeInput(FP file, const FileMap::value_type& entry, int64_t bytes) {
#ifdef unix
  if (ferror(file)) {
    printerr(entry.first.c_str());
    return false;
  }
#endif
  if (bytes==entry.second.size) return true;
  printUTF8(entry.first.c_str(), stderr);
  fprintf(stderr, ": size changed during backup\n");
  return false;
}

// Append in streaming mode. Each file is a separate block. Large files
// are split at the configured block size.
void packStreams(const Options& options, Update& update, OutputArchive& out) {
  int64_t total_done=0;
  StringBuffer sb(update.blocksize+4096-128);
  std::optional<CompressJob> job(std::in_place, options.threads, &out);
  for (unsigned fi=0; fi<update.candidates.size(); ++fi) {
    FileMap::iterator p=update.candidates[fi];
    print_progress(update.total_size, total_done, options.summary);
    if (options.summary<=0) {
      printf("+ ");
      printUTF8(p->first.c_str());
      printf(" %1.0f\n", p->second.size+0.0);
    }
    FileHandle in(p->first.c_str(), RB);
    if (!in) {
      printerr(p->first.c_str());
      update.total_size-=p->second.size;
      ++update.errors;
      continue;
    }
    uint64_t i=0;
    size_t submitted=0;
    const int BUFSIZE=4096;
    char buf[BUFSIZE];
    while (true) {
      int r=fread(buf, 1, BUFSIZE, in.get());
      sb.write(buf, r);
      i+=r;
      if (!r && !completeInput(in.get(), *p, i)) {
        ++update.errors;
        sb.resize(0);
        if (submitted) {
          // Only this file owns the last submitted blocks. Drain the
          // ordered queue before rewinding past them, then resume packing.
          job->write(sb, nullptr, "");
          job->join();
          int64_t rewind=0;
          for (size_t k=0; k<submitted; ++k)
            rewind+=job->csize.at(job->csize.size()-1-k);
          out.seek(-rewind, SEEK_CUR);
          job.emplace(options.threads, &out);
        }
        break;
      }
      if (r==0 || sb.size()+BUFSIZE>update.blocksize) {
        string filename="";
        string comment="";
        if (i==sb.size()) {  // first block?
          filename=renamePath(options, p->first);
          comment=itos(p->second.date);
          if ((p->second.attr&255)>0) {
            comment+=" ";
            comment+=char(p->second.attr&255);
            comment+=itos(p->second.attr>>8);
          }
        }
        total_done+=sb.size();
        job->write(sb, filename.c_str(), options.method, comment.c_str());
        ++submitted;
        assert(sb.size()==0);
      }
      if (r==0) break;
    }
  }
  job->write(sb, nullptr, "");  // signal end of input
  job->join();
}

void packFragments(const Options& options, ArchiveState& state, Update& update,
                   FragmentIndex& htinv, CompressJob& job) {
  int64_t total_done=0;
  // Compress until end of last file
  assert(options.method!="");
  StringBuffer sb(update.blocksize+4096-128);  // block to compress
  unsigned frags=0;    // number of fragments in sb
  unsigned redundancy=0;  // estimated bytes that can be compressed out of sb
  unsigned text=0;     // number of fragents containing text
  unsigned exe=0;      // number of fragments containing x86 (exe, dll)
  const int ON=4;      // number of order-1 tables to save
  unsigned char o1prev[ON*256]={0};  // last ON order 1 predictions
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SCAN)
  fragment_scan::Input input(update.maxFragment);
#else
  libzpaq::Array<char> fragbuf(update.maxFragment);
#endif
  // A zero threshold disables hash-based splits, leaving the size limit.
  const unsigned threshold=options.fragment<=22 ? 1u<<(22-options.fragment) : 0;

  // For each file to be added
  for (unsigned fi=0; fi<=update.candidates.size(); ++fi) {
    FileHandle in;
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SCAN)
    input.reset();
#else
    unsigned char buf[4096];
    std::span<const unsigned char> unread;
#endif
    if (fi<update.candidates.size()) {
      assert(update.candidates[fi]->second.ptr.size()==0);
      FileMap::iterator p=update.candidates[fi];

      // Open input file
      in.open(p->first.c_str(), RB);
      if (!in) {  // skip if not found
        p->second.date=0;
        update.total_size-=p->second.size;
        printerr(p->first.c_str());
        ++update.errors;
        continue;
      }
      p->second.data=1;  // add
    }

    // Read fragments
    int64_t fsize=0, bytesRead=0;  // unique bytes, total bytes
    for (unsigned fj=0; true; ++fj) {
      int64_t sz=0;  // fragment size;
      unsigned hits=0;  // correct prediction count
      bool eof=fi==update.candidates.size();
      unsigned htptr=0;  // fragment index
      char sha1result[20]={0};  // fragment hash
      const char* fragment=nullptr;
      unsigned char o1[256]={0};  // order 1 context -> predicted byte
      if (fi<update.candidates.size()) {
        libzpaq::SHA1 sha1;
        assert(in);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SCAN)
        const auto bytes=input.next(in.get(), update.minFragment, threshold, hits, o1, eof);
        fragment=bytes.data();
        sz=bytes.size();
        sha1.write(fragment, sz);
#else
        int c1=0;  // previous byte
        unsigned h=0;  // rolling hash for finding fragment boundaries
        while (true) {
          if (unread.empty()) {
            unread={buf, fread(buf, 1, sizeof(buf), in.get())};
            if (unread.empty()) {
              eof=true;
              break;
            }
          }
          const unsigned c=unread.front();
          unread=unread.subspan(1);
          const bool predicted=c==o1[c1];
          hits+=predicted;
          h=(h+c+1)*(predicted ? 314159265u : 271828182u);
          o1[c1]=c;
          c1=c;
          sha1.put(c);
          fragbuf[sz++]=c;
          if (sz>=update.maxFragment || (h<threshold && sz>=update.minFragment))
            break;
        }
        fragment=&fragbuf[0];
#endif
        assert(sz<=update.maxFragment);
        bytesRead+=sz;
        if (eof && !completeInput(in.get(), *update.candidates[fi], bytesRead)) {
          // Earlier fragments may be shared. Keep them available for
          // deduplication, but publish no entry for this incomplete file.
          update.candidates[fi]->second.date=0;
          ++update.errors;
          break;
        }
        total_done+=sz;

        // Look for matching fragment
        assert(uint64_t(sz)==sha1.usize());
        memcpy(sha1result, sha1.result(), 20);
        htptr=htinv.find(sha1result);
      }  // end if fi<update.candidates.size()

      if (htptr==0) {  // not matched or last block

        // Analyze fragment for redundancy, x86, text.
        // Test for text: letters, digits, '.' and ',' followed by spaces
        //   and no invalid UTF-8.
        // Test for exe: 139 (mov reg, r/m) in lots of contexts.
        // 4 tests for redundancy, measured as hits/sz. Take the highest of:
        //   1. Successful prediction count in o1.
        //   2. Non-uniform distribution in o1 (counted in o2).
        //   3. Fraction of zeros in o1 (bytes never seen).
        //   4. Fraction of matches between o1 and previous o1 (o1prev).
        int text1=0, exe1=0;
        int64_t h1=sz;
        unsigned char o1ct[256]={0};  // counts of bytes in o1
        static constexpr auto discount=[] {
          std::array<unsigned char, 256> table{};
          for (std::size_t i=0; i<table.size(); ++i)
            table[i]=32768/((i+1)*204);
          return table;
        }();
        for (int i=0; i<256; ++i) {
          if (o1ct[o1[i]]<255) h1-=(sz*discount[o1ct[o1[i]]++])>>15;
          if (o1[i]==' ' && (isalnum(i) || i=='.' || i==',')) ++text1;
          if (o1[i] && (i<9 || i==11 || i==12 || (i>=14 && i<=31) || i>=240))
            --text1;
          if (i>=192 && i<240 && o1[i] && (o1[i]<128 || o1[i]>=192))
            --text1;
          if (o1[i]==139) ++exe1;
        }
        text1=(text1>=3);
        exe1=(exe1>=5);
        if (sz>0) h1=h1*h1/sz; // Test 2: near 0 if random.
        unsigned h2=h1;
        if (h2>hits) hits=h2;
        h2=o1ct[0]*sz/256;  // Test 3: bytes never seen or that predict 0.
        if (h2>hits) hits=h2;
        h2=0;
        for (int i=0; i<256*ON; ++i)  // Test 4: compare to previous o1.
          h2+=o1prev[i]==o1[i&255];
        h2=h2*sz/(256*ON);
        if (h2>hits) hits=h2;
        if (hits>sz) hits=sz;

        // Start a new block if the current block is almost full, or at
        // the start of a file that won't fit or doesn't share mutual
        // information with the current block, or last file.
        bool newblock=false;
        if (frags>0 && fj==0 && fi<update.candidates.size()) {
          const int64_t esize=update.candidates[fi]->second.size;
          const int64_t newsize=sb.size()+esize+(esize>>14)+4096+frags*4;
          if (newsize>update.blocksize/4 && redundancy<sb.size()/128) newblock=true;
          if (newblock) {  // test for mutual information
            unsigned ct=0;
            for (unsigned i=0; i<256*ON; ++i)
              if (o1prev[i] && o1prev[i]==o1[i&255]) ++ct;
            if (ct>ON*2) newblock=false;
          }
          if (newsize>=update.blocksize) newblock=true;  // won't fit?
        }
        if (sb.size()+sz+80+frags*4>=update.blocksize) newblock=true; // full?
        if (fi==update.candidates.size()) newblock=true;  // last file?
        if (frags<1) newblock=false;  // block is empty?

        // Pad sb with fragment size list, then compress
        if (newblock) {
          assert(frags>0);
          assert(frags<state.fragments.size());
          for (unsigned i=state.fragments.size()-frags; i<state.fragments.size(); ++i)
            puti<4>(sb, state.fragments[i].usize);  // list of frag sizes
          puti<4>(sb, 0); // omit first frag ID to make block movable
          puti<4>(sb, frags);  // number of frags
          string m=options.method;
          bool prepare=false;
          if (isdigit(options.method[0])) {
            const unsigned estimate=redundancy/(sb.size()/256+1);
            const unsigned kind=(exe>frags)*2+(text>frags);
#if defined(ZPAQ_JIT_A64) && defined(ZPAQ_NATIVE_A64)
            // Only large, ordinary numeric methods that necessarily
            // model the full input (BWT or context mixing). Hints never
            // select a model or authorize an executable mapping.
            const unsigned type=estimate*4+kind;
            if (sb.size()>=(1u<<18) && m.find_first_not_of("0123456789")==string::npos)
              prepare=(m[0]=='3' && type>=48 && (type>=640 || (type&1))) ||
                      (m[0]=='4' && type>=48) || m[0]>='5';
#endif
            m+=","+itos(estimate)+","+itos(kind);
          }
          string fn="jDC"+itos(options.date, 14)+"d"+itos(state.fragments.size()-frags, 10);
          print_progress(update.total_size, total_done, options.summary);
          if (options.summary<=0)
            printf("[%u..%u] %u -method %s\n",
                unsigned(state.fragments.size())-frags, unsigned(state.fragments.size())-1,
                unsigned(sb.size()), m.c_str());
          if (options.method[0]!='i')
            job.write(sb, fn.c_str(), m, nullptr, prepare);
          else {  // index: don't compress data
            job.csize.push_back(sb.size());
            sb.resize(0);
          }
          assert(sb.size()==0);
          update.blocklist.push_back(state.fragments.size()-frags);  // mark block start
          frags=redundancy=text=exe=0;
          memset(o1prev, 0, sizeof(o1prev));
        }

        // Append the new fragment to sb and update block statistics
        assert(sz==0 || fi<update.candidates.size());
        sb.write(fragment, sz);
        ++frags;
        redundancy+=hits;
        exe+=exe1*4;
        text+=text1*2;
        if (sz>=update.minFragment) {
          memmove(o1prev, o1prev+256, 256*(ON-1));
          memcpy(o1prev+256*(ON-1), o1, 256);
        }
      }  // end if frag not matched or last block

      // Update Fragment and ptr list
      if (fi<update.candidates.size()) {
        if (htptr==0) {
          htptr=state.fragments.size();
          state.fragments.emplace_back(sha1result, sz);
          htinv.update();
          fsize+=sz;
        }
        update.candidates[fi]->second.ptr.push_back(htptr);
      }
      if (eof) break;
    }  // end for each fragment fj
    if (fi<update.candidates.size() && update.candidates[fi]->second.date) {
      update.dedupesize+=fsize;
      FileMap::iterator p=update.candidates[fi];
      print_progress(update.total_size, total_done, options.summary);
      if (options.summary<=0) {
        string newname=renamePath(options, p->first.c_str());
        FileMap::iterator a=state.entries.find(newname);
        if (a==state.entries.end() || a->second.date==0) printf("+ ");
        else printf("# ");
        printUTF8(p->first.c_str());
        if (newname!=p->first) {
          printf(" -> ");
          printUTF8(newname.c_str());
        }
        printf(" %1.0f", p->second.size+0.0);
        if (fsize!=p->second.size) printf(" -> %1.0f", fsize+0.0);
        printf("\n");
      }
    }
  }  // end for each file fi
  assert(sb.size()==0);
  job.write(sb, nullptr, "");  // signal end of input
}

}  // namespace zpaq
