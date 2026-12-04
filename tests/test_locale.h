#ifndef IQXMLRPC_TEST_LOCALE_H
#define IQXMLRPC_TEST_LOCALE_H

#include <clocale>
#include <initializer_list>
#include <string>

namespace iqxmlrpc_test {

// Sets the first installed locale from names that shows a quirk (quirk()
// returns true in it), and restores the old locale when it goes out of
// scope. A test that needs the quirk passes without checks when active()
// is false: CI runners have few locales.
class Quirk_locale {
public:
  Quirk_locale(std::initializer_list<const char*> names, bool (*quirk)()):
    old_(std::setlocale(LC_ALL, nullptr))
  {
    for (const char* name : names) {
      if (std::setlocale(LC_ALL, name) && quirk()) {
        active_ = true;
        return;
      }
    }
    std::setlocale(LC_ALL, old_.c_str());
  }

  ~Quirk_locale() { std::setlocale(LC_ALL, old_.c_str()); }

  Quirk_locale(const Quirk_locale&) = delete;
  Quirk_locale& operator=(const Quirk_locale&) = delete;

  bool active() const { return active_; }

private:
  std::string old_;
  bool active_ = false;
};

} // namespace iqxmlrpc_test

#endif
