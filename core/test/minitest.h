// minitest: dependency-free test framework (C++17).
#pragma once
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace minitest {
struct Case {
  const char* name;
  void (*fn)();
};
inline std::vector<Case>& cases() {
  static std::vector<Case> v;
  return v;
}
inline int& failures() {
  static int n = 0;
  return n;
}
struct Registrar {
  Registrar(const char* name, void (*fn)()) { cases().push_back({name, fn}); }
};
template <typename T>
auto show(const T& v, int) -> decltype((void)(std::declval<std::ostream&>() << v), std::string()) {
  std::ostringstream os;
  os << v;
  return os.str();
}
template <typename T>
std::string show(const T&, long) {
  return "<unprintable>";
}
}  // namespace minitest

#define TEST(name)                                                      \
  static void minitest_##name();                                        \
  static ::minitest::Registrar minitest_reg_##name(#name, minitest_##name); \
  static void minitest_##name()

#define ASSERT_TRUE(x)                                                         \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::cerr << __FILE__ << ":" << __LINE__ << ": ASSERT_TRUE(" #x ") failed\n"; \
      ++::minitest::failures();                                                \
      return;                                                                  \
    }                                                                          \
  } while (0)

#define ASSERT_EQ(a, b)                                                        \
  do {                                                                         \
    auto&& minitest_a = (a);                                                   \
    auto&& minitest_b = (b);                                                   \
    if (!(minitest_a == minitest_b)) {                                         \
      std::cerr << __FILE__ << ":" << __LINE__ << ": ASSERT_EQ(" #a ", " #b ") failed: "  \
                << ::minitest::show(minitest_a, 0) << " vs "                   \
                << ::minitest::show(minitest_b, 0) << "\n";                    \
      ++::minitest::failures();                                                \
      return;                                                                  \
    }                                                                          \
  } while (0)

// Runs every registered test. Returns the number of failed tests.
inline int runAllTests() {
  int passed = 0, failed = 0;
  for (const auto& c : ::minitest::cases()) {
    int before = ::minitest::failures();
    c.fn();
    if (::minitest::failures() == before) {
      ++passed;
    } else {
      ++failed;
      std::cerr << "FAILED: " << c.name << "\n";
    }
  }
  std::cout << passed << " passed, " << failed << " failed" << std::endl;
  return failed;
}
