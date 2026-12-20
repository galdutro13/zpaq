// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/extract_jobs.h"
#include "archive/io.h"
#include "archive/selection.h"
#include "archive/progress.h"
#include "platform/encoding.h"
#include <bit>
#include <new>
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_INDEXED)
#include "libzpaq/aarch64/indexed.hpp"
#endif

namespace zpaq {

// Reserve the next block under the state lock. No lock is held while
// reading the archive, decompressing the block or checking its hashes.
bool ExtractJob::selectBlock(size_t& next) {
  std::lock_guard<std::mutex> guard(mutex);
  const size_t count=state.blocks.size();
  for (size_t i=0; i<count; ++i) {
    size_t k=i+next;
    if (k>=count) k-=count;
    Block& block=state.blocks[k];
    if (block.ready()) {
      block.state=Block::State::WORKING;
      next=k;
      return true;
    }
  }
  return false;
}

void decompressThread(ExtractJob& job, const InputKey& key) {
  int jobNumber;
  {
    std::lock_guard<std::mutex> guard(job.mutex);
    jobNumber=++job.job;
  }

  InputArchive in(job.options.archive.c_str(), job.options.password, &key);
  if (!in.isopen()) return;
  size_t next=0;
  if (!job.selectBlock(next)) return;
  // Avoid reallocating the first complete block in small increments on
  // every reader. Round up for reuse and leave room for a first write
  // exactly at the boundary. Larger or partial blocks grow on demand.
  const Block& firstBlock=job.state.blocks[next];
  const bool smallBlock=firstBlock.size==firstBlock.frags && firstBlock.usize<=(1<<20);
  StringBuffer out(smallBlock ? std::bit_ceil(unsigned(firstBlock.usize))+1 : 0);
  do {
    Block& b=job.state.blocks[next];

    // Get uncompressed size of block
    unsigned output_size=0;  // minimum size to decompress
    assert(b.start>0);
    for (unsigned j=0; j<b.size; ++j) {
      assert(b.start+j<job.state.fragments.size());
      assert(job.state.fragments[b.start+j].usize>=0);
      output_size+=job.state.fragments[b.start+j].usize;
    }

    // Decompress
    std::unique_ptr<uint32_t[]> offsets;
    double mem=0;  // how much memory used to decompress
    try {
      assert(b.start>0);
      assert(b.start<job.state.fragments.size());
      assert(b.size>0);
      assert(b.start+b.size<=job.state.fragments.size());
      in.seek(b.offset, SEEK_SET);
      libzpaq::Decompresser d;
      d.setInput(&in);
      out.resize(0);
      assert(b.usize>=0);
      assert(b.usize<=0xffffffffu);
      out.setLimit(b.usize);
      d.setOutput(&out);
      if (!d.findBlock(&mem)) error("archive block not found");
      {
        std::lock_guard<std::mutex> guard(job.mutex);
        if (mem>job.maxMemory) job.maxMemory=mem;
      }
      while (d.findFilename()) {
        d.readComment();
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_INDEXED)
        if (b.size==b.frags && !job.options.password) {
          const int64_t used=in.tell()-b.offset-d.buffered();
          const auto extent=used>=0 && used<b.bsize ? b.bsize-used : 0;
          libzpaq::IndexedBlock::extract(d, in, extent, b.usize, output_size, out);
        }
        else
#endif
        {
          while (out.size()<output_size) {
            if (!d.decompress(1<<14)) break;
          }
        }
        {
          std::lock_guard<std::mutex> guard(job.mutex);
          print_progress(job.total_size, job.total_done, job.options.summary);
          if (job.options.summary<=0)
            printf("[%d..%d] -> %1.0f\n", b.start, b.start+b.size-1,
                out.size()+0.0);
        }
        if (out.size()>=output_size) break;
        d.readSegmentEnd();
      }
      if (out.size()<output_size) {
        {
          std::lock_guard<std::mutex> guard(job.mutex);
          fflush(stdout);
          fprintf(stderr, "output [%d..%d] %d of %d bytes\n",
               b.start, b.start+b.size-1, int(out.size()), output_size);
        }
        error("unexpected end of compressed data");
      }

      // Verify fragment checksums if present
      auto remaining=out.view();
      // Reordered references can otherwise rescan the entire prefix on
      // every write. Keep short blocks and verification-only runs direct.
      if (!job.options.dotest && b.size>=64 && remaining.size()<=UINT32_MAX)
        offsets.reset(new (std::nothrow) uint32_t[b.size]);
      libzpaq::SHA1 sha1;
      assert(b.extracted==0);
      for (unsigned j=b.start; j<b.start+b.size; ++j) {
        assert(j>0 && j<job.state.fragments.size());
        const auto& fragment=job.state.fragments[j];
        const size_t size=fragment.usize;
        if (size>remaining.size()) error("Incomplete decompression");
        if (offsets) offsets[j-b.start]=uint32_t(out.size()-remaining.size());
        sha1.write(remaining.data(), size);
        remaining=remaining.subspan(size);
        if (memcmp(sha1.result(), fragment.sha1, sizeof(fragment.sha1))) {
          {
            std::lock_guard<std::mutex> guard(job.mutex);
            fflush(stdout);
            fprintf(stderr, "Job %d: fragment %u size %d checksum failed\n",
                   jobNumber, j, fragment.usize);
          }
          error("bad checksum");
        }
        ++b.extracted;
      }
    }

    // If out of memory, let another thread try
    catch (std::bad_alloc& e) {
      std::lock_guard<std::mutex> guard(job.mutex);
      fflush(stdout);
      fprintf(stderr, "Job %d killed: %s\n", jobNumber, e.what());
      b.state=Block::State::READY;
      b.extracted=0;
      out.resize(0);
      return;
    }

    // Other errors: assume bad input
    catch (std::exception& e) {
      std::lock_guard<std::mutex> guard(job.mutex);
      fflush(stdout);
      fprintf(stderr, "Job %d: skipping [%u..%u] at %1.0f: %s\n",
              jobNumber, b.start+b.extracted, b.start+b.size-1,
              b.offset+0.0, e.what());
      continue;
    }

    // Write the files in entries that point to this block
    std::lock_guard<std::mutex> writing(job.write_mutex);
    for (auto p : b.files) {
      if (p->second.date==0 || p->second.data<0
          || p->second.data>=int64_t(p->second.ptr.size()))
        continue;  // don't write

      // Look for pointers to this block
      const vector<unsigned>& ptr=p->second.ptr;
      int64_t offset=0;  // write offset
      int64_t position=-1;  // unknown if resuming an open file from another block
      for (unsigned j=0; j<ptr.size(); ++j) {
        if (ptr[j]<b.start || ptr[j]>=b.start+b.extracted) {
          offset+=job.state.fragments[ptr[j]].usize;
          continue;
        }

        // Close last opened file if different
        if (p!=job.lastdt) {
          if (job.outf) {
            assert(job.lastdt!=job.state.entries.end());
            assert(job.lastdt->second.date);
            assert(job.lastdt->second.data
                   <int64_t(job.lastdt->second.ptr.size()));
            if (!job.outf.reset()) {
              printerr(job.lastdt->first.c_str());
              // At least the last buffered fragment was not committed.
              --job.lastdt->second.data;
            }
          }
          job.lastdt=job.state.entries.end();
        }

        // Open file for output
        if (job.lastdt==job.state.entries.end()) {
          string filename=renamePath(job.options, p->first);
          assert(!job.outf);
          if (p->second.data==0) {
            if (!job.options.dotest && !makepath(filename)) break;
            if (job.options.summary<=0) {
              std::lock_guard<std::mutex> guard(job.mutex);
              print_progress(job.total_size, job.total_done, job.options.summary);
              printf("> ");
              printUTF8(filename.c_str());
              printf("\n");
            }
            if (!job.options.dotest) {
              job.outf.open(filename.c_str(), WB);
              if (!job.outf) {
                std::lock_guard<std::mutex> guard(job.mutex);
                printerr(filename.c_str());
              }
#ifndef unix
              else if ((p->second.attr&0x200ff)==0x20000+'w') {  // sparse?
                DWORD br=0;
                if (!DeviceIoControl(job.outf.get(), FSCTL_SET_SPARSE,
                    NULL, 0, NULL, 0, &br, NULL))  // set sparse attribute
                  printerr(filename.c_str());
              }
#endif
            }
          }
          else if (!job.options.dotest)
            job.outf.open(filename.c_str(), RBPLUS);  // update existing file
          if (!job.options.dotest && !job.outf) break;  // skip errors
          job.lastdt=p;
          position=0;  // both WB and RBPLUS open at the beginning
          assert(job.options.dotest || job.outf);
        }
        assert(job.lastdt==p);

        // Combine consecutive fragments into a single write
        assert(offset>=0);
        const unsigned begin=j;
        const unsigned first=ptr[j];
        uint64_t usize=job.state.fragments[first].usize;
        assert(usize<=0x7fffffff);
        assert(b.start+b.size<=job.state.fragments.size());
        while (j+1<ptr.size() && ptr[j+1]==ptr[j]+1
               && ptr[j+1]<b.start+b.size
               && job.state.fragments[ptr[j+1]].usize>=0
               && usize+job.state.fragments[ptr[j+1]].usize<=0x7fffffff) {
          assert(job.state.fragments[ptr[j+1]].usize>=0);
          usize+=job.state.fragments[ptr[++j]].usize;
        }
        assert(usize<=0x7fffffff);
        if (!job.options.dotest) {
          // The checksum pass validated all lengths before any write.
          // Fall back to summation if there is no auxiliary table.
          uint64_t q=0;
          if (offsets) q=offsets[first-b.start];
          else {
            for (unsigned k=b.start; k<first; ++k)
              q+=job.state.fragments[k].usize;
          }
          assert(q+usize<=out.size());

          // Skip all-zero ranges except the final one, which sets the size.
          uint64_t nz=q;
          if (j+1<ptr.size())
            while (nz<q+usize && out.c_str()[nz]==0) ++nz;
          if (nz<q+usize || j+1==ptr.size()) {
            // Consecutive output ranges need no seek (which flushes stdio).
            // A hole or unsuccessful write requires an explicit reposition.
            const bool positioned=position==offset || fseeko(job.outf.get(), offset, SEEK_SET)==0;
            if (!positioned || fwrite(out.c_str()+q, 1, usize, job.outf.get())!=usize
                || writeFailed(job.outf.get())) {
              printerr(renamePath(job.options, p->first).c_str());
              job.outf.reset();
              job.lastdt=job.state.entries.end();
              break;
            }
            position=offset+int64_t(usize);
          }
        }
        p->second.data+=j-begin+1;
        assert(p->second.data<=int64_t(ptr.size()));
        offset+=usize;
        {
          std::lock_guard<std::mutex> guard(job.mutex);
          job.total_done+=usize;
        }

        // Close file. If this is the last fragment then set date and attr.
        // Do not set read-only attribute in Windows yet.
        if (p->second.data==int64_t(ptr.size())) {
          assert(p->second.date);
          assert(job.lastdt!=job.state.entries.end());
          assert(job.options.dotest || job.outf);
          if (!job.options.dotest) {
            assert(job.outf);
            string fn=renamePath(job.options, p->first);
            int64_t attr=p->second.attr;
            int64_t date=p->second.date;
            if ((p->second.attr&0x1ff)=='w'+256) attr=0;  // read-only?
            if (!close(fn.c_str(), date, attr, job.outf.release())) {
              printerr(fn.c_str());
              p->second.data-=j-begin+1;
            }
          }
          job.lastdt=job.state.entries.end();
        }
      } // end for j
    } // end for ip
  } while (job.selectBlock(next));
}

}  // namespace zpaq
