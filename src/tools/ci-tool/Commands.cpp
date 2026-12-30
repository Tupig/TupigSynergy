/* SPDX-License-Identifier: MIT */

#include "Commands.h"

#include <string>
#include <vector>

namespace synergy::ci {

// 各命令在各自的翻译单元里注册，避免一个文件长到无法维护。
CommandEntry versionConsistencyEntry();
CommandEntry encodingEntry();
CommandEntry translationsEntry();
CommandEntry addReleaseVariantsEntry();
CommandEntry sbomEntry();
CommandEntry cveReportEntry();
CommandEntry qtTreeEntry();
CommandEntry trimQtSdkEntry();
CommandEntry testTrimQtSdkEntry();

const std::vector<CommandEntry> &commands()
{
  static const std::vector<CommandEntry> table = {
      versionConsistencyEntry(), encodingEntry(), translationsEntry(), addReleaseVariantsEntry(), sbomEntry(),
      cveReportEntry(),          qtTreeEntry(),   trimQtSdkEntry(),    testTrimQtSdkEntry(),
  };
  return table;
}

Command findCommand(const std::string &name)
{
  for (const auto &entry : commands()) {
    if (name == entry.name)
      return entry.run;
  }
  return nullptr;
}

} // namespace synergy::ci
