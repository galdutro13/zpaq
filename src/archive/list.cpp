// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/operations.h"
#include "archive/reader.h"
#include "archive/selection.h"
#include "archive/deduplication.h"
#include "platform/time.h"
#include <charconv>

namespace zpaq {

static string attrToString(int64_t attrib) {
  string r="     ";
  if ((attrib&255)=='u') {
    r[0]="0pc3d5b7 9lBsDEF"[(attrib>>20)&15];
    for (int i=0; i<4; ++i)
      r[4-i]=(attrib>>(8+3*i))%8+'0';
  }
  else if ((attrib&255)=='w') {
    // Display legacy flags without applying them to the host filesystem.
    r.clear();
    for (int i=0; i<32; ++i)
      if ((attrib>>(i+8))&1) r+="RHS DAdFTprCoIEivs89012345678901"[i];
    if (r.size()<5) r.resize(5, ' ');
  }
  return r;
}

// -all sets a minimum width. Only the root itself carries version totals.
static unsigned versionRoot(const string& name, unsigned width) {
  if (!width || name.size()<=width || !name.ends_with('/')) return 0;
  unsigned version=0;
  const char* slash=name.data()+name.size()-1;
  const auto [end, ec]=std::from_chars(name.data(), slash, version);
  return ec==std::errc{} && end==slash ? version : 0;
}

// Return p<q for sorting files by decreasing size, then fragment ID list
static bool compareFragmentList(FileMap::const_iterator p, FileMap::const_iterator q) {
  if (p->second.size!=q->second.size) return p->second.size>q->second.size;
  if (p->second.ptr<q->second.ptr) return true;
  if (q->second.ptr<p->second.ptr) return false;
  if (p->second.data!=q->second.data) return p->second.data<q->second.data;
  return p->first<q->first;
}

// Count live entries during the existing pass, so a history with many
// deletions does not reserve a listing slot for every tombstone.
static size_t sumDirectorySizes(FileMap& entries) {
  size_t live=0;
  // FileMap orders a directory before its contiguous range of descendants.
  // Keep only the ancestors present in this (possibly filtered) map.
  vector<FileMap::iterator> parents;
  for (auto p=entries.begin(); p!=entries.end(); ++p) {
    if (p->second.date) ++live;
    while (!parents.empty() && !p->first.starts_with(parents.back()->first))
      parents.pop_back();
    for (auto parent : parents)
      parent->second.size+=p->second.size;
    if (p->first.ends_with('/')) {
      // The original prefix scan included a directory's own trailing slash.
      p->second.size+=p->second.size;
      parents.push_back(p);
    }
  }
  return live;
}

static void orderFiles(const Options& options, ArchiveState& state,
                       vector<FileMap::iterator>& filelist) {
  // Make list of files to list. List each external file preceded
  // by the matching internal file, if any. Then list any unmatched
  // internal files at the end.
  for (FileMap::iterator p=state.external.begin(); p!=state.external.end(); ++p) {
    FileMap::iterator a=state.entries.find(renamePath(options, p->first));
    if (a!=state.entries.end() && (options.all || a->second.date)) {
      a->second.data='-';
      filelist.push_back(a);
    }
    p->second.data='+';
    filelist.push_back(p);
  }
  for (FileMap::iterator a=state.entries.begin(); a!=state.entries.end(); ++a) {
    if (a->second.data!='-' && (options.all || a->second.date)) {
      a->second.data='-';
      filelist.push_back(a);
    }
  }

  // Only the first K entries are inspected in summary mode. Sorting the
  // entire list is faster once the heap would hold a large fraction of it.
  if (options.summary>0) {
    const size_t k=options.summary;
    if (k<=filelist.size()/8)
      std::partial_sort(filelist.begin(), filelist.begin()+k, filelist.end(), compareFragmentList);
    else
      sort(filelist.begin(), filelist.end(), compareFragmentList);
  }
}

// List contents
int list(const Options& options) {
  ArchiveState state;

  // Read archive into entries, which may be "" for empty.
  int64_t csize=0;
  int readErrors=0;
  if (options.archive!="") csize=readArchive(options, state, options.archive.c_str(), &readErrors);

  // Read external files into external
  for (unsigned i=0; i<options.files.size(); ++i)
    scanDirectory(options, state.external, options.files[i].c_str());
  if (options.files.size()) printf("%d external files.\n", int(state.external.size()));
  printf("\n");

  const size_t live=sumDirectorySizes(state.entries);
  sumDirectorySizes(state.external);
  vector<FileMap::iterator> filelist;
  filelist.reserve((options.all ? state.entries.size() : live)+state.external.size());
  orderFiles(options, state, filelist);

  // List
  int64_t usize=0;
  unsigned matches=0, mismatches=0, internal=0, external=0,
           duplicates=0;  // counts
  for (unsigned fi=0;
       fi<filelist.size() && (options.summary<=0 || int(fi)<options.summary); ++fi) {
    FileMap::iterator p=filelist[fi];

    // Compare external files
    if (options.summary<=0 && p->second.data=='-' && fi+1<filelist.size()
        && filelist[fi+1]->second.data=='+') {
      FileMap::const_iterator p1=filelist[fi+1];
      if ((options.force && equalFile(state.fragments, p, p1->first.c_str()))
          || (!options.force && p->second.date==p1->second.date
              && p->second.size==p1->second.size
              && (!p->second.attr || !p1->second.attr
                  || p->second.attr==p1->second.attr))) {
        p->second.data='=';
        ++fi;
      }
      else
        p->second.data='#';
    }

    // Compare with previous file in summary
    if (options.summary>0 && fi>0 && p->second.date && p->first!=""
        && p->first[p->first.size()-1]!='/'
        && p->second.ptr.size()
        && filelist[fi-1]->second.ptr==p->second.ptr)
      p->second.data='^';

    if (p->second.data=='=') ++matches;
    if (p->second.data=='#') ++mismatches;
    if (p->second.data=='-') ++internal;
    if (p->second.data=='+') ++external;
    if (p->second.data=='^') ++duplicates;

    // List selected comparison results
    if (!strchr(options.nottype.c_str(), p->second.data)) {
      if (p->first!="" && p->first[p->first.size()-1]!='/')
        usize+=p->second.size;
      printf("%c %s %12.0f ", char(p->second.data),
          dateToString(p->second.date).c_str(), p->second.size+0.0);
      if (!options.noattributes)
        printf("%s ", attrToString(p->second.attr).c_str());
      fputs(p->first.c_str(), stdout);
      if (options.summary<0) {  // frag pointers
        const vector<unsigned>& ptr=p->second.ptr;
        bool hyphen=false;
        for (int j=0; j<int(ptr.size()); ++j) {
          if (j==0 || j==int(ptr.size())-1 || ptr[j]!=ptr[j-1]+1
              || ptr[j]!=ptr[j+1]-1) {
            if (!hyphen) printf(" ");
            hyphen=false;
            printf("%d", ptr[j]);
          }
          else {
            if (!hyphen) printf("-");
            hyphen=true;
          }
        }
      }
      const unsigned v=versionRoot(p->first, options.all);
      if (v>0 && v<state.versions.size()) {  // version info
        printf(" +%d -%d -> %1.0f", state.versions[v].updates, state.versions[v].deletes,
            (v+1<state.versions.size() ? state.versions[v+1].offset : csize)-state.versions[v].offset+0.0);
        if (options.summary<0)  // print fragment range
          printf(" %u-%u", state.versions[v].firstFragment,
              v+1<state.versions.size()?state.versions[v+1].firstFragment-1:unsigned(state.fragments.size())-1);
      }
      printf("\n");
    }
  }  // end for i = each file version

  // Compute dedupe size
  int64_t ddsize=0, allsize=0;
  unsigned nfiles=0, nfrags=0, unknown_frags=0, refs=0;
  vector<bool> ref(state.fragments.size());
  for (FileMap::const_iterator p=state.entries.begin(); p!=state.entries.end(); ++p) {
    if (p->second.date) {
      ++nfiles;
      for (unsigned j=0; j<p->second.ptr.size(); ++j) {
        unsigned k=p->second.ptr[j];
        if (k>0 && k<state.fragments.size()) {
          ++refs;
          if (state.fragments[k].usize>=0) allsize+=state.fragments[k].usize;
          if (!ref[k]) {
            ref[k]=true;
            ++nfrags;
            if (state.fragments[k].usize>=0) ddsize+=state.fragments[k].usize;
            else ++unknown_frags;
          }
        }
      }
    }
  }

  // Print archive statistics
  printf("\n"
      "%1.6f MB of %1.6f MB (%d files) shown\n"
      "  -> %1.6f MB (%u refs to %u of %u frags) after dedupe\n"
      "  -> %1.6f MB compressed.\n",
       usize/1000000.0, allsize/1000000.0, nfiles,
       ddsize/1000000.0, refs, nfrags, unsigned(state.fragments.size())-1,
       (csize+state.indexedDataSize-state.declaredDataSize)/1000000.0);
  if (unknown_frags)
    printf("%d fragments have unknown size\n", unknown_frags);
  if (options.files.size())
    printf(
       "%d =same, %d #different, %d +external, %d -internal\n",
        matches, mismatches, external, internal);
  if (options.summary>0)
    printf("%d of largest %d files are ^duplicates\n",
        duplicates, options.summary);
  if (state.indexedDataSize!=state.declaredDataSize)  // index?
    printf("Note: %1.0f of %1.0f compressed bytes are in archive\n",
        state.declaredDataSize+0.0, state.indexedDataSize+0.0);
  return readErrors>0;
}

}  // namespace zpaq
