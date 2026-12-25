#pragma once
// Test helpers: files from the Impostor Studio repository (IE_REPO_ROOT) and test output folders.
#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace ie::test {

inline std::filesystem::path repoRoot() { return std::filesystem::path(IE_REPO_ROOT); }

inline std::vector<uint8_t> readFile(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  REQUIRE_MESSAGE(in.good(), "cannot open " << p.string());
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

inline std::vector<uint8_t> readRepoFile(const std::string& relative) { return readFile(repoRoot() / relative); }

}  // namespace ie::test
