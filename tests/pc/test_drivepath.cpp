// SPDX-License-Identifier: GPL-3.0-or-later
// A whole PC drive's folder (runtime/pc/drivepath.h): only a dump whose real data folder ends in
// the folders data_as names below the drive has one. In particular, a dump without contents/ must
// not put the drive in the folder above the dump.
#include <cstdio>
#include <string>

#include "pc/drivepath.h"

static int failed;
static void same(const std::string &got, const std::string &want, const char *what) {
    printf("%s%s: \"%s\"%s\n", got == want ? "ok    " : "FAIL  ", what, got.c_str(),
           got == want ? "" : (" (want \"" + want + "\")").c_str());
    failed += got != want;
}

int main() {
    const std::string as = "D:\\JDZ-001\\contents\\data", drive = "D:\\JDZ-001";
    same(hk::pc::drive_root("X:/dump/contents/data", as, drive), "X:/dump", "the cabinet shape");
    same(hk::pc::drive_root("X:\\dump\\CONTENTS\\Data\\", as, drive), "X:\\dump", "case, \\ and a \\ at the end");
    same(hk::pc::drive_root("X:/dump/data", as, drive), "", "no contents: nothing, not the folder above the dump");
    same(hk::pc::drive_root("X:/dump/contents/other", as, drive), "", "another last folder");
    same(hk::pc::drive_root("X:/dump/xcontents/data", as, drive), "", "a folder whose name only ends in contents");
    same(hk::pc::drive_root("X:/dump/contents/data", "E:\\contents\\data", drive), "", "data_as not under the drive");
    printf(failed ? "%d FAILED\n" : "drive paths ok\n", failed);
    return failed ? 1 : 0;
}
