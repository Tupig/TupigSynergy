/* SPDX-License-Identifier: MIT */

// 把 vcpkg `install --dry-run` 计划转成 CycloneDX 1.5 SBOM。对应原
// scripts/ci/generate-vcpkg-sbom.py。
//
// 计划里列出将要构建的每个包（目标与宿主），版本来自 vcpkg.json 固定的
// builtin-baseline，例如：
//
//   The following packages will be built and installed:
//       openssl:x64-linux@3.5.0#1 -- git+https://github.com/microsoft/vcpkg:...
//
// 用法：synergy-ci generate-vcpkg-sbom <dry-run-output> <output-sbom.json>

#include "Commands.h"
#include "Json.h"
#include "Text.h"

#include <cstdio>
#include <ctime>
#include <map>
#include <random>
#include <regex>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

struct PackageVersion
{
  std::string version;
  std::string portVersion;
};

// 一行计划：可选 "*"（已修改）、端口名、可选 [特性]、可选 :三元组、
// @版本、可选 #端口版本、可选 " -- 来源"。
const std::regex kPlanLine(
    R"(^\s+\*?\s*([A-Za-z0-9][A-Za-z0-9_-]*)(?:\[[^\]]*\])?(?::[a-z0-9_-]+)?@([^#\s]+)(?:#([0-9]+))?(?:\s+--\s+.*)?$)"
);

std::map<std::string, PackageVersion> parsePlan(const std::string &text)
{
  std::map<std::string, PackageVersion> packages;
  for(const auto &line : splitLines(text))
  {
    std::smatch match;
    if(!std::regex_match(line, match, kPlanLine))
      continue;
    const std::string name = toLower(match[1].str());
    // 宿主与目标三元组可能重复列出同一个端口；取第一次出现，
    // 两者都解析自同一 baseline。
    if(packages.count(name) > 0)
      continue;
    packages[name] = PackageVersion{match[2].str(), match[3].matched ? match[3].str() : std::string()};
  }
  return packages;
}

// RFC 4122 v4 UUID，用于 SBOM 的 serialNumber。
std::string uuid4()
{
  static std::random_device device;
  static std::mt19937_64 engine(device());
  std::uniform_int_distribution<unsigned int> byte(0, 255);

  unsigned char raw[16];
  for(auto &item : raw)
    item = static_cast<unsigned char>(byte(engine));
  raw[6] = static_cast<unsigned char>((raw[6] & 0x0F) | 0x40);
  raw[8] = static_cast<unsigned char>((raw[8] & 0x3F) | 0x80);

  static const char *hex = "0123456789abcdef";
  std::string out;
  for(std::size_t i = 0; i < 16; ++i)
  {
    if(i == 4 || i == 6 || i == 8 || i == 10)
      out.push_back('-');
    out.push_back(hex[raw[i] >> 4]);
    out.push_back(hex[raw[i] & 0x0F]);
  }
  return out;
}

std::string utcTimestamp()
{
  const std::time_t now = std::time(nullptr);
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &now);
#else
  gmtime_r(&now, &utc);
#endif
  char buffer[32];
  std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
  return buffer;
}

json::Value buildSbom(const std::map<std::string, PackageVersion> &packages)
{
  json::Value components = json::Value::makeArray();
  for(const auto &[name, info] : packages)
  {
    json::Value component = json::Value::makeObject();
    component.set("type", json::Value::makeString("library"));
    component.set("name", json::Value::makeString(name));
    component.set("version", json::Value::makeString(info.version));
    if(name == "brotli")
    {
      // 固定的扫描器会把通用 purl 展开到所有同名厂商，所以改用 cpe。
      component.set("cpe", json::Value::makeString("cpe:2.3:a:google:brotli:" + info.version + ":*:*:*:*:-:*:*"));
    }
    else
    {
      component.set("purl", json::Value::makeString("pkg:generic/" + name + "@" + info.version));
    }
    if(!info.portVersion.empty())
    {
      json::Value property = json::Value::makeObject();
      property.set("name", json::Value::makeString("vcpkg:port-version"));
      property.set("value", json::Value::makeString(info.portVersion));
      json::Value properties = json::Value::makeArray();
      properties.push(std::move(property));
      component.set("properties", std::move(properties));
    }
    components.push(std::move(component));
  }

  json::Value tool = json::Value::makeObject();
  tool.set("name", json::Value::makeString("synergy-ci generate-vcpkg-sbom"));
  json::Value tools = json::Value::makeArray();
  tools.push(std::move(tool));

  json::Value rootComponent = json::Value::makeObject();
  rootComponent.set("type", json::Value::makeString("application"));
  rootComponent.set("name", json::Value::makeString("TuPig Synergy"));

  json::Value metadata = json::Value::makeObject();
  metadata.set("timestamp", json::Value::makeString(utcTimestamp()));
  metadata.set("component", std::move(rootComponent));
  metadata.set("tools", std::move(tools));

  json::Value sbom = json::Value::makeObject();
  sbom.set("bomFormat", json::Value::makeString("CycloneDX"));
  sbom.set("specVersion", json::Value::makeString("1.5"));
  sbom.set("serialNumber", json::Value::makeString("urn:uuid:" + uuid4()));
  sbom.set("version", json::Value::makeNumber(1));
  sbom.set("metadata", std::move(metadata));
  sbom.set("components", std::move(components));
  return sbom;
}

int runGenerateSbom(const std::vector<std::string> &args)
{
  if(args.size() != 2)
  {
    std::fprintf(stderr, "usage: synergy-ci generate-vcpkg-sbom <dry-run-output> <output-sbom.json>\n");
    return 2;
  }

  const auto plan = readFile(args[0]);
  if(!plan)
  {
    std::fprintf(stderr, "error: cannot read %s\n", args[0].c_str());
    return 1;
  }

  const auto packages = parsePlan(*plan);
  if(packages.empty())
  {
    std::fprintf(stderr, "error: no packages found in %s\n", args[0].c_str());
    return 1;
  }

  const std::string text = buildSbom(packages).dump(2) + "\n";
  if(!writeFile(args[1], text))
  {
    std::fprintf(stderr, "error: cannot write %s\n", args[1].c_str());
    return 1;
  }
  std::printf("wrote %s with %zu components\n", args[1].c_str(), packages.size());
  return 0;
}

}  // namespace

CommandEntry sbomEntry()
{
  return {"generate-vcpkg-sbom", runGenerateSbom,
          "Convert a vcpkg install --dry-run plan into a CycloneDX 1.5 SBOM."};
}

}  // namespace synergy::ci
