/* SPDX-License-Identifier: MIT */

// 依赖审计门禁：读 cve-bin-tool 的 json2 报告并决定是否放行。对应原
// scripts/ci/check-cve-report.py。
//
// 门禁模式（默认）：打印严重度汇总；任何达到或超过阈值的发现即退出 1。
// 阈值默认 critical —— 这是依赖审计流程约定的策略：critical 阻断，
// high 只报告。
//
// 例外：--exceptions 指向一个 JSON 文件，列出已接受且有书面理由的发现
// （"exceptions": [{"cve": ..., "product": ..., "reason": ...}]）。命中的
// 发现会连理由一起打印且不阻断，其余仍按正常策略。该文件随仓库入库，
// 每条例外都可审查，并在每次基线升级时复核。
//
// 自检模式（--expect-any）：除非报告里出现列出的至少一个 CVE 编号，
// 否则退出 1。依赖审计工作流用故意带漏洞版本的夹具跑扫描，扫描器静默
// 失效（无法匹配输入是它典型的失败方式）时这个自检会失败。
//
// 用法：synergy-ci check-cve-report <report.json> [--fail-severity critical|high]
//                                  [--exceptions <path>] [--expect-any CVE-x,CVE-y]

#include "Commands.h"
#include "Json.h"
#include "Text.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

int severityOf(std::string_view name)
{
  static const std::map<std::string, int> order = {
      {"UNKNOWN", 0},
      {"LOW", 1},
      {"MEDIUM", 2},
      {"HIGH", 3},
      {"CRITICAL", 4},
  };
  // 未知严重度按 UNKNOWN 处理，与原实现一致。
  const auto found = order.find(toUpper(trim(name)));
  return found == order.end() ? 0 : found->second;
}

const json::Value *vulnerabilities(const json::Value &report)
{
  return report.find("vulnerabilities");
}

std::vector<const json::Value *> loadEntries(const json::Value &report)
{
  std::vector<const json::Value *> entries;
  const json::Value *root = vulnerabilities(report);
  if(!root)
    return entries;
  const json::Value *sources = root->find("report");
  if(!sources || !sources->isArray())
    return entries;
  for(const auto &source : sources->items())
  {
    const json::Value *list = source.find("entries");
    if(!list || !list->isArray())
      continue;
    for(const auto &entry : list->items())
      entries.push_back(&entry);
  }
  return entries;
}

std::string field(const json::Value &entry, const char *key)
{
  return entry.stringAt(key);
}

// Python 的 json.dumps 默认在 ":" 与 "," 后带一个空格；汇总行要与原输出
// 逐字一致，所以紧凑序列化后再补上这两个空格。
std::string pythonStyleJson(const std::string &compact)
{
  std::string out;
  out.reserve(compact.size() + 8);
  for(const char c : compact)
  {
    out.push_back(c);
    if(c == ':' || c == ',')
      out.push_back(' ');
  }
  return out;
}

int runCheckCveReport(const std::vector<std::string> &args)
{
  if(args.empty())
  {
    std::fprintf(stderr, "usage: synergy-ci check-cve-report <report.json> [options]\n");
    return 2;
  }

  const fs::path reportPath = args[0];
  std::error_code code;
  if(!fs::is_regular_file(reportPath, code))
  {
    std::fprintf(stderr, "error: report not found: %s\n", reportPath.string().c_str());
    return 1;
  }

  bool hasExpectAny = false;
  std::vector<std::string> expectAny;
  std::string failSeverity = "critical";
  std::string exceptionsPath;

  for(std::size_t i = 1; i < args.size(); ++i)
  {
    const std::string &option = args[i];
    const auto value = [&](const char *name) -> std::optional<std::string> {
      if(i + 1 >= args.size())
      {
        std::fprintf(stderr, "error: %s needs a value\n", name);
        return std::nullopt;
      }
      return args[++i];
    };
    if(option == "--expect-any")
    {
      const auto text = value("--expect-any");
      if(!text)
        return 2;
      hasExpectAny = true;
      std::string item;
      for(std::size_t k = 0; k <= text->size(); ++k)
      {
        if(k == text->size() || (*text)[k] == ',')
        {
          const std::string_view trimmed = trim(item);
          if(!trimmed.empty())
            expectAny.emplace_back(trimmed);
          item.clear();
          continue;
        }
        item.push_back((*text)[k]);
      }
    }
    else if(option == "--fail-severity")
    {
      const auto text = value("--fail-severity");
      if(!text)
        return 2;
      failSeverity = toLower(*text);
    }
    else if(option == "--exceptions")
    {
      const auto text = value("--exceptions");
      if(!text)
        return 2;
      exceptionsPath = *text;
    }
    else
    {
      std::fprintf(stderr, "error: unknown option %s\n", option.c_str());
      return 2;
    }
  }

  if(failSeverity != "critical" && failSeverity != "high")
  {
    std::fprintf(stderr, "error: --fail-severity must be critical or high\n");
    return 2;
  }

  json::Value exceptionsDoc;
  std::vector<const json::Value *> exceptions;
  if(!exceptionsPath.empty())
  {
    if(!fs::is_regular_file(fs::path(exceptionsPath), code))
    {
      std::fprintf(stderr, "error: exceptions file not found: %s\n", exceptionsPath.c_str());
      return 2;
    }
    std::string error;
    if(!json::parseFile(exceptionsPath, exceptionsDoc, error))
    {
      std::fprintf(stderr, "error: cannot parse exceptions file: %s\n", error.c_str());
      return 2;
    }
    const json::Value *list = exceptionsDoc.find("exceptions");
    if(list && list->isArray())
    {
      for(const auto &item : list->items())
        exceptions.push_back(&item);
    }
  }

  json::Value report;
  std::string parseError;
  if(!json::parseFile(reportPath.string(), report, parseError))
  {
    std::fprintf(stderr, "error: cannot parse report: %s\n", parseError.c_str());
    return 1;
  }

  const auto entries = loadEntries(report);
  std::set<std::string> foundIds;
  for(const auto *entry : entries)
  {
    const std::string id = field(*entry, "cve_number");
    if(!id.empty())
      foundIds.insert(id);
  }

  if(hasExpectAny)
  {
    std::vector<std::string> matched;
    for(const auto &id : foundIds)
    {
      if(std::find(expectAny.begin(), expectAny.end(), id) != expectAny.end())
        matched.push_back(id);
    }
    std::sort(matched.begin(), matched.end());
    if(matched.empty())
    {
      std::string listed;
      for(const auto &item : expectAny)
      {
        if(!listed.empty())
          listed += ", ";
        listed += item;
      }
      std::fprintf(
          stderr,
          "self-test FAILED: none of [%s] found in %s; scan found %zu entries\n",
          listed.c_str(),
          reportPath.string().c_str(),
          entries.size()
      );
      return 1;
    }
    std::string detected;
    for(const auto &item : matched)
    {
      if(!detected.empty())
        detected += ", ";
      detected += item;
    }
    std::printf("self-test passed: detected %s\n", detected.c_str());
    return 0;
  }

  const int threshold = severityOf(failSeverity);
  const json::Value *root = vulnerabilities(report);
  const json::Value *summary = root ? root->find("summary") : nullptr;
  std::printf(
      "severity summary: %s\n",
      summary ? pythonStyleJson(summary->dump(0)).c_str() : std::string("{}").c_str()
  );

  const auto matchingException = [&](const json::Value &entry) -> const json::Value * {
    const std::string number = toUpper(field(entry, "cve_number"));
    const std::string product = toLower(field(entry, "product"));
    for(const auto *item : exceptions)
    {
      if(toUpper(item->stringAt("cve")) != number)
        continue;
      const std::string wanted = toLower(item->stringAt("product"));
      if(!wanted.empty() && wanted != product)
        continue;
      return item;
    }
    return nullptr;
  };

  std::vector<const json::Value *> blocking;
  std::vector<std::pair<const json::Value *, const json::Value *>> accepted;
  for(const auto *entry : entries)
  {
    if(severityOf(field(*entry, "severity")) < threshold)
      continue;
    const json::Value *exception = matchingException(*entry);
    if(!exception)
      blocking.push_back(entry);
    else
      accepted.emplace_back(entry, exception);
  }

  if(!accepted.empty())
  {
    std::printf("accepted exceptions (%s):\n", exceptionsPath.c_str());
    std::sort(accepted.begin(), accepted.end(), [](const auto &left, const auto &right) {
      return field(*left.first, "cve_number") < field(*right.first, "cve_number");
    });
    for(const auto &[entry, exception] : accepted)
    {
      std::printf(
          "  %s %s %s\n", field(*entry, "cve_number").c_str(), field(*entry, "product").c_str(),
          field(*entry, "version").c_str()
      );
      const std::string reason = exception->stringAt("reason");
      std::printf("    reason: %s\n", reason.empty() ? "<missing reason>" : reason.c_str());
    }
  }

  if(!blocking.empty())
  {
    std::printf("findings at or above %s:\n", failSeverity.c_str());
    std::sort(blocking.begin(), blocking.end(), [](const auto *left, const auto *right) {
      const std::string leftId = field(*left, "cve_number");
      const std::string rightId = field(*right, "cve_number");
      if(leftId != rightId)
        return leftId < rightId;
      return field(*left, "product") < field(*right, "product");
    });
    for(const auto *entry : blocking)
    {
      std::printf(
          "  %s %s %s (severity %s)\n", field(*entry, "cve_number").c_str(),
          field(*entry, "product").c_str(), field(*entry, "version").c_str(),
          field(*entry, "severity").c_str()
      );
    }
    std::fprintf(
        stderr, "dependency audit failed: %zu finding(s) at or above %s\n", blocking.size(),
        failSeverity.c_str()
    );
    return 1;
  }

  std::printf("dependency audit passed: no findings at or above %s\n", failSeverity.c_str());
  return 0;
}

}  // namespace

CommandEntry cveReportEntry()
{
  return {"check-cve-report", runCheckCveReport,
          "Gate a cve-bin-tool report (json2 format) and support a self-test mode."};
}

}  // namespace synergy::ci
