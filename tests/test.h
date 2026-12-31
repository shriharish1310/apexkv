#pragma once

// A small test runner, so that the project builds with nothing but a compiler.
// Each tests/*_test.cpp file becomes its own program.

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace apexkv::test {

struct Case {
  const char* name;
  std::function<void()> run;
};

inline std::vector<Case>& Cases() {
  static std::vector<Case> cases;
  return cases;
}

struct Registrar {
  Registrar(const char* name, std::function<void()> run) { Cases().push_back({name, run}); }
};

[[noreturn]] inline void Fail(const char* file, int line, const std::string& what) {
  std::cerr << file << ":" << line << ": check failed: " << what << std::endl;
  std::_Exit(1);
}

// A fresh directory that is deleted when the test ends.
class TempDir {
 public:
  TempDir() {
    std::random_device random;
    path_ = std::filesystem::temp_directory_path() /
            ("apexkv-test-" + std::to_string(random()) + std::to_string(random()));
    std::filesystem::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  std::filesystem::path operator/(const std::string& name) const { return path_ / name; }
  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

inline std::string ReadAll(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

inline void WriteAll(const std::filesystem::path& path, const std::string& data) {
  std::ofstream(path, std::ios::binary | std::ios::trunc) << data;
}

// Copies a database that is still open, as a crash would leave it.
inline void CopyDb(const std::filesystem::path& from, const std::filesystem::path& to) {
  std::filesystem::create_directories(to);
  for (const auto& file : std::filesystem::directory_iterator(from)) {
    if (file.path().filename() == "LOCK") continue;
    std::filesystem::copy_file(file.path(), to / file.path().filename());
  }
}

inline std::vector<std::filesystem::path> FilesWithExtension(const std::filesystem::path& dir,
                                                             const std::string& extension) {
  std::vector<std::filesystem::path> found;
  for (const auto& file : std::filesystem::directory_iterator(dir)) {
    if (file.path().extension() == extension) found.push_back(file.path());
  }
  return found;
}

}  // namespace apexkv::test

#define TEST(name)                                                         \
  static void Test_##name();                                               \
  static const apexkv::test::Registrar registrar_##name(#name, Test_##name); \
  static void Test_##name()

#define CHECK(condition)                                             \
  do {                                                               \
    if (!(condition)) apexkv::test::Fail(__FILE__, __LINE__, #condition); \
  } while (0)

#define CHECK_OK(expression)                                                        \
  do {                                                                              \
    const ::apexkv::Status check_status = (expression);                             \
    if (!check_status.ok()) {                                                       \
      apexkv::test::Fail(__FILE__, __LINE__, #expression " = " + check_status.ToString()); \
    }                                                                               \
  } while (0)

int main() {
  for (const auto& test : apexkv::test::Cases()) {
    test.run();
    std::cout << "  ok " << test.name << "\n";
  }
  return apexkv::test::Cases().empty() ? 1 : 0;
}
