/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant Core.
 *
 * Ghoti.io Defiant Core is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License version
 * 3 as published by the Free Software Foundation.
 *
 * Ghoti.io Defiant Core is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * libFuzzer harness for what the language negotiation parses: an
 * `Accept-Language` header, the list of prefixes and the list of methods. Any
 * byte string is either one or is refused, and a list that is accepted is the
 * list its own spelling reads back as.
 */

#include "../../src/language/language_internal.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

template <typename Fn>
void Stable(Fn parse, const std::string & in, char * out, char * again) {
  char why[160];
  size_t n = 0;
  size_t m = 0;
  if (parse(in.data(), in.size(), out, &n, why, sizeof why) &&
      (!parse(out, n, again, &m, why, sizeof why) || n != m ||
          std::memcmp(out, again, n) != 0)) {
    std::abort();
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  static char out[GDEFCORE_LANGUAGE_PREFIXES_SIZE];
  static char again[GDEFCORE_LANGUAGE_PREFIXES_SIZE];
  /* An exact-size copy, so a read past the end is a read past the block. */
  const std::string in(reinterpret_cast<const char *>(data), size);
  GDEFCORE_Accept_Range ranges[GDEFCORE_ACCEPT_LANGUAGE_RANGES_MAX];
  const size_t n = gdefcore_lang_accept_parse(in.data(), in.size(), ranges);
  for (size_t i = 0; i < n; i++) {
    if (ranges[i].q < 0 || ranges[i].q > 1000 || ranges[i].len == 0 ||
        ranges[i].tag < in.data() ||
        ranges[i].tag + ranges[i].len > in.data() + in.size()) {
      std::abort();
    }
  }
  /* The lists are bounded by the settings' text limit before they get here. */
  if (size <= 4096) {
    Stable(gdefcore_lang_prefix_list, in, out, again);
    Stable(gdefcore_lang_method_list, in, out, again);
  }
  return 0;
}
