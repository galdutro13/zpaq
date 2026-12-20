// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/options.h"
#include "archive/model.h"
#include <string_view>

namespace zpaq {

string append_path(string a, std::string_view b);
string renamePath(const Options& options, string name);
bool isSelected(const Options& options, const char* filename, bool renamed=false);
void scanDirectory(const Options& options, FileMap& external, string filename);

}  // namespace zpaq
