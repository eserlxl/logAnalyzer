// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef LOGANALYZER_CI_LESS_H
#define LOGANALYZER_CI_LESS_H

#include <string>
#include <algorithm>
#include <map> // Although not directly used in CaseInsensitiveLess, it's frequently used with it.

namespace LogAnalyzerInternal { // Using a distinct namespace to avoid conflict with class LogAnalyzer

// Case-insensitive comparator for strings
struct CaseInsensitiveLess {
  struct NoCaseCompare {
    static unsigned char toLowerChar(char c) noexcept {
      const auto uc = static_cast<unsigned char>(c);
      if (uc >= static_cast<unsigned char>('A') && uc <= static_cast<unsigned char>('Z')) {
        return static_cast<unsigned char>(uc + ('a' - 'A'));
      }
      return uc;
    }

    bool operator()(char c1, char c2) const noexcept {
      return toLowerChar(c1) < toLowerChar(c2);
    }
  };
  bool operator()(const std::string &s1, const std::string &s2) const {
    return std::lexicographical_compare(s1.begin(), s1.end(), s2.begin(),
                                        s2.end(), NoCaseCompare());
  }
};

} // namespace LogAnalyzerInternal

#endif // LOGANALYZER_CI_LESS_H
