// SPDX-License-Identifier: GPL-3.0-or-later
// HID outputs' devices (runtime/host/hidout.cpp): how lights files name them, two controllers
// of one model told apart, and the Writer's reports, against pretend devices only (a Port of
// the test's own: no HID device of the PC is listed, opened or written to).
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "host/hidout.h"

using namespace hk::hidout;

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

// A pretend lit controller: `lamps` one-bit outputs in one report without an ID
static Device pad(const std::string &path, uint16_t vid, uint16_t pid, int iface, const std::string &serial,
                  const std::string &place, int lamps = 12) {
    Device d;
    d.path = path;
    d.vid = vid;
    d.pid = pid;
    d.interface = iface;
    d.serial = serial;
    d.place = place;
    d.name = "Pretend Pad";
    for (int k = 0; k < lamps; k++) {
        hk::hid::OutputField f;
        f.bit_offset = (uint32_t)k;
        f.usage_page = 0x0a;
        f.usage = (uint16_t)(k + 1);
        d.layout.fields.push_back(f);
    }
    d.layout.report_bytes[0] = (uint32_t)(lamps + 7) / 8;
    return d;
}

// The pretend devices' side: what was opened, each one's last report, how many were written
struct Bench {
    std::vector<Device> devices;
    std::map<std::string, std::vector<uint8_t>> last;   // path -> the last report (its ID first)
    std::map<std::string, int> writes, opens;
    std::vector<std::string *> handles;
    int lists = 0;
    std::string refuse;   // a path whose writes fail
    Port port() {
        Port p;
        p.list = [this] {
            lists++;
            return devices;
        };
        p.open = [this](const Device &d) -> void * {
            opens[d.path]++;
            handles.push_back(new std::string(d.path));
            return handles.back();
        };
        p.write = [this](void *dev, const uint8_t *data, size_t n, std::string &why) {
            const std::string &path = *(std::string *)dev;
            if (path == refuse) {
                why = "unplugged";
                return false;
            }
            last[path].assign(data, data + n);
            writes[path]++;
            return true;
        };
        p.close = [](void *) {};
        return p;
    }
    ~Bench() {
        for (auto *h : handles) delete h;
    }
};

static Spec spec(const char *s) {
    Spec sp;
    CHECK(parse_spec(s, sp));
    return sp;
}

int main() {
    // --- how a lights file names an output
    {
        Spec s;
        CHECK(parse_spec("hid:1ccf:8048:0/3", s) && s.vid == 0x1ccf && s.pid == 0x8048 && s.interface == 0 && s.unit == 1 && s.field == 3);
        CHECK(parse_spec("hid:1ccf:8048/11", s) && s.interface == -1 && s.unit == 1 && s.field == 11);
        CHECK(parse_spec("hid:1ccf:8048:0@2/3", s) && s.interface == 0 && s.unit == 2 && s.field == 3);
        CHECK(parse_spec("hid:1CCF:8048@3/0 ", s) && s.interface == -1 && s.unit == 3 && s.field == 0);
        CHECK(parse_spec("hid:0f0d:00c1:1@1/7", s) && s.interface == 1 && s.unit == 1 && s.field == 7);
        for (const char *bad : {"", "hid:", "hid:1ccf", "hid:1ccf:8048", "hid:1ccf:8048:0", "hid:1ccf:8048:0/", "hid:1ccf:8048:0@/3",
                                "hid:1ccf:8048:0@0/3", "hid:1ccf:8048:0@2", "hid:1ccf:8048:0/x", "hid:1ccf:8048:0/3x", "hid:1ccf:8048:0/-1",
                                "hid:12345:8048/0", "led:1ccf:8048/0", "hid:1ccf:8048:0@2@3/1"})
            CHECK(!parse_spec(bad, s));
    }

    // --- two controllers of one model: each has a name of its own, and keeps it
    {
        // (no serial numbers, as cheap controllers have none: the port tells them apart)
        std::vector<Device> a = {pad("/dev/hidraw7", 0x1ccf, 0x8048, 0, "", "/sys/devices/usb1/1-4/1-4:1.0/x/hidraw/hidraw7"),
                                 pad("/dev/hidraw3", 0x1ccf, 0x8048, 0, "", "/sys/devices/usb1/1-2/1-2:1.0/x/hidraw/hidraw3"),
                                 pad("/dev/hidraw5", 0x0f0d, 0x00c1, 1, "", "/sys/devices/usb1/1-3/1-3:1.1/x/hidraw/hidraw5")};
        number(a);
        CHECK(a[0].id == "1ccf:8048:0@2" && a[0].unit == 2 && a[0].of == 2);
        CHECK(a[1].id == "1ccf:8048:0" && a[1].unit == 1 && a[1].of == 2);
        CHECK(a[2].id == "0f0d:00c1:1" && a[2].unit == 1 && a[2].of == 1);
        CHECK(format_spec(a[0], 4) == "hid:1ccf:8048:0@2/4" && format_spec(a[1], 4) == "hid:1ccf:8048:0/4");
        CHECK(shown_name(a[0]) == "Pretend Pad #2" && shown_name(a[1]) == "Pretend Pad #1" && shown_name(a[2]) == "Pretend Pad");
        // what the launcher writes for a device names that device again, and no other
        for (auto &d : a) CHECK(pick(a, spec(format_spec(d, 0).c_str())) == &d);
        int count = 0;
        CHECK(pick(a, spec("hid:1ccf:8048/0"), &count) == &a[1] && count == 2);   // no "@": the first, as before
        CHECK(pick(a, spec("hid:1ccf:8048:0@3/0"), &count) == nullptr && count == 2);
        CHECK(pick(a, spec("hid:1ccf:8048:1/0"), &count) == nullptr && count == 0);

        // plugged in the other order (the hidraw numbers swap), in the same ports: the same names
        std::vector<Device> b = {pad("/dev/hidraw3", 0x1ccf, 0x8048, 0, "", "/sys/devices/usb1/1-4/1-4:1.0/y/hidraw/hidraw3"),
                                 pad("/dev/hidraw7", 0x1ccf, 0x8048, 0, "", "/sys/devices/usb1/1-2/1-2:1.0/y/hidraw/hidraw7")};
        number(b);
        CHECK(b[0].id == "1ccf:8048:0@2" && b[1].id == "1ccf:8048:0");

        // with serial numbers of their own, they keep their names in any port
        std::vector<Device> c = {pad("/dev/hidraw3", 0x1ccf, 0x8048, 0, "B0002", "/sys/devices/usb1/1-2/1-2:1.0/z/hidraw/hidraw3"),
                                 pad("/dev/hidraw7", 0x1ccf, 0x8048, 0, "B0001", "/sys/devices/usb1/1-4/1-4:1.0/z/hidraw/hidraw7")};
        number(c);
        CHECK(c[0].id == "1ccf:8048:0@2" && c[1].id == "1ccf:8048:0");
        std::swap(c[0].place, c[1].place);
        number(c);
        CHECK(c[0].id == "1ccf:8048:0@2" && c[1].id == "1ccf:8048:0");
    }

    // --- the Writer: each controller's lamps go to that controller
    {
        Bench bench;
        bench.devices = {pad("/dev/hidraw3", 0x1ccf, 0x8048, 0, "", "port-a"), pad("/dev/hidraw7", 0x1ccf, 0x8048, 0, "", "port-b")};
        Writer w(bench.port());
        // as a game starts: every lamp of the file off, one flush
        for (const char *s : {"hid:1ccf:8048:0/0", "hid:1ccf:8048:0/1", "hid:1ccf:8048:0@2/0", "hid:1ccf:8048:0@2/1"}) CHECK(w.set(spec(s), false));
        w.flush();
        CHECK(bench.lists == 1);
        CHECK(bench.opens["/dev/hidraw3"] == 1 && bench.opens["/dev/hidraw7"] == 1);   // both, once each
        CHECK(bench.writes["/dev/hidraw3"] == 1 && bench.writes["/dev/hidraw7"] == 1);   // both dark from the start
        CHECK(bench.last["/dev/hidraw3"] == (std::vector<uint8_t>{0, 0, 0}) && bench.last["/dev/hidraw7"] == (std::vector<uint8_t>{0, 0, 0}));

        CHECK(w.set(spec("hid:1ccf:8048:0/0"), true));   // player 1's lamp: the first controller alone
        w.flush();
        CHECK(bench.last["/dev/hidraw3"] == (std::vector<uint8_t>{0, 0x01, 0}));
        CHECK(bench.last["/dev/hidraw7"] == (std::vector<uint8_t>{0, 0, 0}) && bench.writes["/dev/hidraw7"] == 1);

        CHECK(w.set(spec("hid:1ccf:8048:0@2/1"), true));   // player 2's: the second alone
        CHECK(w.set(spec("hid:1ccf:8048:0@2/9"), true));
        w.flush();
        CHECK(bench.last["/dev/hidraw7"] == (std::vector<uint8_t>{0, 0x02, 0x02}));
        CHECK(bench.last["/dev/hidraw3"] == (std::vector<uint8_t>{0, 0x01, 0}) && bench.writes["/dev/hidraw3"] == 2);

        // one lamp on both controllers (a line with two outputs)
        for (const char *s : {"hid:1ccf:8048:0/5", "hid:1ccf:8048:0@2/5"}) CHECK(w.set(spec(s), true));
        w.flush();
        CHECK(bench.last["/dev/hidraw3"] == (std::vector<uint8_t>{0, 0x21, 0}) && bench.last["/dev/hidraw7"] == (std::vector<uint8_t>{0, 0x22, 0x02}));

        // nothing changed: nothing written
        CHECK(w.set(spec("hid:1ccf:8048:0/5"), true));
        w.flush();
        CHECK(bench.writes["/dev/hidraw3"] == 3 && bench.writes["/dev/hidraw7"] == 3);

        // a third one the file names isn't there, and a field the controller doesn't have
        CHECK(!w.set(spec("hid:1ccf:8048:0@3/0"), true));
        CHECK(!w.set(spec("hid:1ccf:8048:0@3/0"), true));
        CHECK(!w.set(spec("hid:1ccf:8048:0@2/12"), true));
        CHECK(!w.set(spec("hid:dead:beef/0"), true));
        CHECK(bench.lists == 1 && bench.opens.size() == 2);
    }

    // --- a controller named with and without its interface is one device: one set of reports
    {
        Bench bench;
        bench.devices = {pad("/dev/hidraw3", 0x1ccf, 0x8048, 0, "", "port-a")};
        Writer w(bench.port());
        CHECK(w.set(spec("hid:1ccf:8048/0"), true));
        CHECK(w.set(spec("hid:1ccf:8048:0/1"), true));
        CHECK(w.set(spec("hid:1ccf:8048:0@1/2"), true));
        w.flush();
        CHECK(bench.opens["/dev/hidraw3"] == 1 && bench.writes["/dev/hidraw3"] == 1);
        CHECK(bench.last["/dev/hidraw3"] == (std::vector<uint8_t>{0, 0x07, 0}));   // (none of the three put out by another)
    }

    // --- one controller stops answering: the other's lamps go on
    {
        Bench bench;
        bench.devices = {pad("/dev/hidraw3", 0x1ccf, 0x8048, 0, "", "port-a"), pad("/dev/hidraw7", 0x1ccf, 0x8048, 0, "", "port-b")};
        Writer w(bench.port());
        bench.refuse = "/dev/hidraw3";
        CHECK(w.set(spec("hid:1ccf:8048:0/0"), true) && w.set(spec("hid:1ccf:8048:0@2/0"), true));
        w.flush();
        CHECK(bench.writes["/dev/hidraw3"] == 0 && bench.last["/dev/hidraw7"] == (std::vector<uint8_t>{0, 0x01, 0}));
        CHECK(!w.set(spec("hid:1ccf:8048:0/0"), false));
        CHECK(w.set(spec("hid:1ccf:8048:0@2/0"), false));
        w.flush();
        CHECK(bench.last["/dev/hidraw7"] == (std::vector<uint8_t>{0, 0, 0}));
    }

    // --- the launcher's Rescan (close, then use again): a controller plugged in since is found
    {
        Bench bench;
        bench.devices = {pad("/dev/hidraw3", 0x1ccf, 0x8048, 0, "", "port-a")};
        Writer w(bench.port());
        CHECK(w.set(spec("hid:1ccf:8048:0/0"), true));
        CHECK(!w.set(spec("hid:1ccf:8048:0@2/0"), true));
        w.flush();
        bench.devices.push_back(pad("/dev/hidraw7", 0x1ccf, 0x8048, 0, "", "port-b"));
        w.close();
        CHECK(w.set(spec("hid:1ccf:8048:0@2/0"), true));
        w.flush();
        CHECK(bench.lists == 2 && bench.last["/dev/hidraw7"] == (std::vector<uint8_t>{0, 0x01, 0}));
    }

    if (g_fail) {
        fprintf(stderr, "hidout: %d check(s) failed\n", g_fail);
        return 1;
    }
    printf("hidout: all checks passed\n");
    return 0;
}
