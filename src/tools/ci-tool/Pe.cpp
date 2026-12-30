/* SPDX-License-Identifier: MIT */

#include "Pe.h"

#include "Text.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace synergy::ci {
namespace {

std::uint16_t readU16(const std::string &data, std::size_t offset)
{
  if(offset + 2 > data.size())
    return 0;
  return static_cast<std::uint16_t>(
      static_cast<unsigned char>(data[offset]) |
      (static_cast<std::uint16_t>(static_cast<unsigned char>(data[offset + 1])) << 8)
  );
}

std::uint32_t readU32(const std::string &data, std::size_t offset)
{
  if(offset + 4 > data.size())
    return 0;
  return static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset])) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 1])) << 8) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 2])) << 16) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 3])) << 24);
}

struct Section
{
  std::uint32_t virtualAddress;
  std::uint32_t virtualSize;
  std::uint32_t rawPointer;
  std::uint32_t rawSize;
};

}  // namespace

const std::set<std::string> &debugCrtLibraries()
{
  static const std::set<std::string> libraries = {
      "MSVCP140D.dll",
      "MSVCP140_1D.dll",
      "MSVCP140_2D.dll",
      "VCRUNTIME140D.dll",
      "VCRUNTIME140_1D.dll",
      "VCRUNTIME140_2D.dll",
      "ucrtbased.dll",
  };
  return libraries;
}

std::set<std::string> peImportedLibraries(const std::filesystem::path &path)
{
  std::set<std::string> imported;
  const auto content = readFile(path);
  if(!content || content->size() < 64)
    return imported;
  const std::string &data = *content;

  // MZ 头
  if(data[0] != 'M' || data[1] != 'Z')
    return imported;

  const std::uint32_t peOffset = readU32(data, 0x3C);
  // PE 签名是 4 字节 "PE\0\0"。用 string_view 显式给长度：传字面量时
  // compare 会按 5 字节（含结尾 NUL）比较，永远不相等。
  static constexpr std::string_view kPeSignature{"PE\0\0", 4};
  if(peOffset + 4 > data.size() || data.compare(peOffset, 4, kPeSignature) != 0)
    return imported;

  const std::size_t coff = peOffset + 4;
  const std::uint16_t sectionCount = readU16(data, coff + 2);
  const std::uint16_t optionalSize = readU16(data, coff + 16);
  const std::size_t optional = coff + 20;
  const std::uint16_t magic = readU16(data, optional);

  // 数据目录紧跟在可选头的固定部分之后，固定部分长度取决于镜像类型。
  const std::size_t directories = optional + (magic == 0x20B ? 112 : 96);
  if(directories + 12 > data.size())
    return imported;

  // 导入目录是数据目录的第二项。
  const std::uint32_t importRva = readU32(data, directories + 8);
  if(importRva == 0)
    return imported;

  const std::size_t sectionTable = optional + optionalSize;
  std::vector<Section> sections;
  sections.reserve(sectionCount);
  for(std::uint16_t index = 0; index < sectionCount; ++index)
  {
    const std::size_t entry = sectionTable + static_cast<std::size_t>(index) * 40;
    if(entry + 24 > data.size())
      return imported;
    sections.push_back(
        Section{readU32(data, entry + 12), readU32(data, entry + 8), readU32(data, entry + 20),
                readU32(data, entry + 16)}
    );
  }

  // RVA → 文件偏移。跨节时按节表对齐；找不到返回空。
  const auto toOffset = [&sections](std::uint32_t rva) -> std::optional<std::size_t> {
    for(const auto &section : sections)
    {
      const std::uint32_t span = section.virtualSize > section.rawSize ? section.virtualSize : section.rawSize;
      if(rva >= section.virtualAddress && rva < section.virtualAddress + span)
        return static_cast<std::size_t>(section.rawPointer) + (rva - section.virtualAddress);
    }
    return std::nullopt;
  };

  const auto offsetResult = toOffset(importRva);
  if(!offsetResult)
    return imported;

  std::size_t offset = *offsetResult;
  // 导入目录项是 20 字节的 IMAGE_IMPORT_DESCRIPTOR，直到全零项结束。
  while(offset + 16 <= data.size())
  {
    const std::uint32_t nameRva = readU32(data, offset + 12);
    if(nameRva == 0)
      break;
    const auto nameOffset = toOffset(nameRva);
    if(!nameOffset)
      break;
    const std::size_t end = data.find('\0', *nameOffset);
    if(end == std::string::npos)
      break;
    imported.insert(data.substr(*nameOffset, end - *nameOffset));
    offset += 20;
  }
  return imported;
}

bool linksDebugCrt(const std::filesystem::path &path)
{
  const auto libraries = peImportedLibraries(path);
  for(const auto &name : libraries)
  {
    if(debugCrtLibraries().count(name) > 0)
      return true;
  }
  return false;
}

}  // namespace synergy::ci
