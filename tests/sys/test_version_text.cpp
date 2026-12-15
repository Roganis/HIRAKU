// SPDX-License-Identifier: GPL-3.0-or-later
// A release's number as people read it (runtime/shell/version.h): a beta's "1.1.0-beta.2" shown as
// "1.1.0 beta 2", a stable release's as it is, anything else untouched.
//
//   test_version_text      exit 0 when all hold
#include <cstdio>
#include <string>

#include "shell/version.h"

namespace {

int failed = 0;
void same(const std::string &in, const std::string &want) {
    const std::string got = hk::version::text(in);
    printf("%s\"%s\" -> \"%s\"%s\n", got == want ? "ok    " : "FAIL  ", in.c_str(), got.c_str(),
           got == want ? "" : (" (wanted \"" + want + "\")").c_str());
    failed += got != want;
}

}  // namespace

int main() {
    same("1.1.0-beta.2", "1.1.0 beta 2");
    same("v1.1.0-beta.2", "1.1.0 beta 2");
    same("1.1.0-beta.10", "1.1.0 beta 10");
    same("1.0.0", "1.0.0");
    same("v1.0.0", "1.0.0");
    same("0.17.0", "0.17.0");
    same("", "");
    same("v", "v");
    same("very", "very");
    same("1.1.0-beta", "1.1.0-beta");
    same("1.1.0-beta.", "1.1.0-beta.");
    same("1.1.0-beta.x", "1.1.0-beta.x");
    same("1.1.0-beta.0", "1.1.0-beta.0");
    same("1.1.0-rc.1", "1.1.0-rc.1");
    const bool b = hk::version::beta_of("1.1.0-beta.2") == 2 && hk::version::beta_of("1.1.0") == 0;
    printf("%sbeta_of\n", b ? "ok    " : "FAIL  ");
    failed += !b;
    printf("%s\n", failed ? "FAILED" : "all hold");
    return failed ? 1 : 0;
}
