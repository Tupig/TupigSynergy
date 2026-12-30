/* SPDX-License-Identifier: MIT */

// 版本一致性检查：vcpkg.json 的 version-string 必须等于 src/cmake/Version.cmake
// 的 MAJOR.MINOR.PATCH。对应原 scripts/ci/check-version-consistency.py。
//
// 用法：synergy-ci check-version-consistency

#include "Commands.h"
#include "Json.h"
#include "Text.h"

#include <cstdio>
#include <regex>
#include <string>

namespace synergy::ci {
namespace {

int runCheckVersionConsistency(const std::vector<std::string> &args)
{
  (void)args;
  const fs::path root = repositoryRoot();
  const fs::path versionCmake = root / "src" / "cmake" / "Version.cmake";
  const fs::path vcpkgJson = root / "vcpkg.json";

  const auto versionText = readFile(versionCmake);
  if(!versionText)
  {
    std::fprintf(stderr, "could not read %s\n", versionCmake.string().c_str());
    return 1;
  }

  const std::regex majorPattern(R"(set\(SYNERGY_VERSION_MAJOR\s+(\d+)\))");
  const std::regex minorPattern(R"(set\(SYNERGY_VERSION_MINOR\s+(\d+)\))");
  const std::regex patchPattern(R"(set\(SYNERGY_VERSION_PATCH\s+(\d+)\))");

  std::smatch majorMatch;
  std::smatch minorMatch;
  std::smatch patchMatch;
  if(!std::regex_search(*versionText, majorMatch, majorPattern) ||
     !std::regex_search(*versionText, minorMatch, minorPattern) ||
     !std::regex_search(*versionText, patchMatch, patchPattern))
  {
    std::fprintf(stderr, "could not parse MAJOR/MINOR/PATCH from %s\n", versionCmake.string().c_str());
    return 1;
  }
  const std::string cmakeBase = majorMatch[1].str() + "." + minorMatch[1].str() + "." + patchMatch[1].str();

  json::Value manifest;
  std::string error;
  if(!json::parseFile(vcpkgJson.string(), manifest, error))
  {
    std::fprintf(stderr, "could not parse %s: %s\n", vcpkgJson.string().c_str(), error.c_str());
    return 1;
  }
  const std::string vcpkgVersion = manifest.stringAt("version-string");
  if(vcpkgVersion.empty())
  {
    std::fprintf(stderr, "missing version-string in %s\n", vcpkgJson.string().c_str());
    return 1;
  }

  if(cmakeBase != vcpkgVersion)
  {
    std::fprintf(
        stderr,
        "version mismatch: Version.cmake base=%s vcpkg.json version-string=%s\n",
        cmakeBase.c_str(),
        vcpkgVersion.c_str()
    );
    return 1;
  }
  std::printf("version OK: %s\n", cmakeBase.c_str());
  return 0;
}

}  // namespace

CommandEntry versionConsistencyEntry()
{
  return {"check-version-consistency", runCheckVersionConsistency,
          "Fail if vcpkg.json version-string disagrees with Version.cmake MAJOR.MINOR.PATCH."};
}

}  // namespace synergy::ci
