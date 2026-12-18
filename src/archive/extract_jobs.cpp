// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/extract_jobs.h"
#include "archive/io.h"
#include "archive/selection.h"
#include "archive/progress.h"
#include "platform/encoding.h"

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
    if (block.state==Block::State::READY && block.size>0 && block.usize>=0) {
      block.state=Block::State::WORKING;
      next=k;
      return true;
    }
  }
  return false;
}

void decompressThread(ExtractJob& job) {
  int jobNumber;
  {
    std::lock_guard<std::mutex> guard(job.mutex);
    jobNumber=++job.job;
  }

  InputArchive in(job.options.archive.c_str(), job.options.password);
  if (!in.isopen()) return;
  StringBuffer out;
  size_t next=0;
  while (job.selectBlock(next)) {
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
        while (out.size()<output_size) {
          if (!d.decompress(1<<14)) break;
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
      uint64_t q=0;  // fragment start
      libzpaq::SHA1 sha1;
      assert(b.extracted==0);
      for (unsigned j=b.start; j<b.start+b.size; ++j) {
        assert(j>0 && j<job.state.fragments.size());
        assert(job.state.fragments[j].usize>=0);
        assert(job.state.fragments[j].usize<=0x7fffffff);
        if (q+job.state.fragments[j].usize>out.size())
          error("Incomplete decompression");
        char sha1result[20];
        sha1.write(out.c_str()+q, job.state.fragments[j].usize);
        memcpy(sha1result, sha1.result(), 20);
        q+=job.state.fragments[j].usize;
        if (memcmp(sha1result, job.state.fragments[j].sha1, 20)) {
          {
            std::lock_guard<std::mutex> guard(job.mutex);
            fflush(stdout);
            fprintf(stderr, "Job %d: fragment %u size %d checksum failed\n",
                   jobNumber, j, job.state.fragments[j].usize);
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
            job.outf.reset();
          }
          job.lastdt=job.state.entries.end();
        }

        // Open file for output
        if (job.lastdt==job.state.entries.end()) {
          string filename=renamePath(job.options, p->first);
          assert(!job.outf);
          if (p->second.data==0) {
            if (!job.options.dotest) makepath(filename);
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
          assert(job.options.dotest || job.outf);
        }
        assert(job.lastdt==p);

        // Find block offset of fragment
        uint64_t q=0;  // fragment offset from start of block
        for (unsigned k=b.start; k<ptr[j]; ++k) {
          assert(k>0);
          assert(k<job.state.fragments.size());
          if (job.state.fragments[k].usize<0) error("streaming fragment in file");
          assert(job.state.fragments[k].usize>=0);
          q+=job.state.fragments[k].usize;
        }
        assert(q+job.state.fragments[ptr[j]].usize<=out.size());

        // Combine consecutive fragments into a single write
        assert(offset>=0);
        ++p->second.data;
        uint64_t usize=job.state.fragments[ptr[j]].usize;
        assert(usize<=0x7fffffff);
        assert(b.start+b.size<=job.state.fragments.size());
        while (j+1<ptr.size() && ptr[j+1]==ptr[j]+1
               && ptr[j+1]<b.start+b.size
               && job.state.fragments[ptr[j+1]].usize>=0
               && usize+job.state.fragments[ptr[j+1]].usize<=0x7fffffff) {
          ++p->second.data;
          assert(p->second.data<=int64_t(ptr.size()));
          assert(job.state.fragments[ptr[j+1]].usize>=0);
          usize+=job.state.fragments[ptr[++j]].usize;
        }
        assert(usize<=0x7fffffff);
        assert(q+usize<=out.size());

        // Write the merged fragment unless they are all zeros and it
        // does not include the last fragment.
        uint64_t nz=q;  // first nonzero byte in fragments to be written
        while (nz<q+usize && out.c_str()[nz]==0) ++nz;
        if (!job.options.dotest && (nz<q+usize || j+1==ptr.size())) {
          fseeko(job.outf.get(), offset, SEEK_SET);
          fwrite(out.c_str()+q, 1, usize, job.outf.get());
        }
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
            if (p->second.data!=int64_t(p->second.ptr.size()))
              date=attr=0;  // not last frag
            close(fn.c_str(), date, attr, job.outf.release());
          }
          job.lastdt=job.state.entries.end();
        }
      } // end for j
    } // end for ip
  }
}

}  // namespace zpaq
