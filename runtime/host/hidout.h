// SPDX-License-Identifier: GPL-3.0-or-later
// HID devices with outputs (lit arcade controllers), through SDL's hidapi.
// A lights file names an output as
//     hid:<vid>:<pid>[:<interface>][@<unit>]/<n>
// with the IDs in hex and n the device's n-th output field (hiddesc.h), e.g.
// hid:1ccf:8048:0/3. With two devices of one model plugged in, "@2" names the
// second (hid:1ccf:8048:0@2/3), "@3" a third; none, or "@1", the first. They are
// counted in the order of their serial numbers, then of where they are plugged in
// (number()). Shared by the runtime and the launcher.
//
// On Linux the device's /dev/hidraw* node must be writable by the user; see
// docs/LIGHTS.md for a udev rule.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "hiddesc.h"

namespace hk::hidout {

struct Device {
    std::string path;              // the OS's path (/dev/hidrawN)
    uint16_t vid = 0, pid = 0;
    int interface = -1;
    std::string name;              // manufacturer and product strings
    std::string serial;            // its serial number ("" = it has none, or it cannot be read)
    std::string place;             // where it is plugged in, as far as the system says (Linux: its sysfs path)
    int unit = 1, of = 1;          // which of the devices of its model it is (from 1), and how many there are
    std::string id;                // "1ccf:8048:0", a second one of the model "1ccf:8048:0@2": what lights files use
    std::string error;             // why it could not be opened ("" = fine)
    hid::OutputLayout layout;
};

// Every HID device with outputs that look like lamps (hid::light_like), whether or
// not this user may open it (Device::error says).
std::vector<Device> enumerate();

// Numbers the devices of one model (the same vendor, product and interface): unit, of and id.
// Their order is by serial number, then by place, then by path, so a controller keeps its
// number while it keeps its serial number or, with none to tell them apart, its USB port.
// enumerate() has done it; the list's own order is kept.
void number(std::vector<Device> &devices);

struct Spec {
    uint16_t vid = 0, pid = 0;
    int interface = -1;            // -1 = any
    int unit = 1;                  // which of the devices these name, from 1
    int field = 0;
};
bool parse_spec(const std::string &s, Spec &out);
std::string format_spec(const Device &d, int field);
std::string field_label(const Device &d, int field);   // "3: LED: Generic Indicator (report 2)"
std::string shown_name(const Device &d);               // its name; "<name> #2" when there are several of its model
// The device a spec names (its unit-th of that vendor, product and interface, in number()'s
// order), or null; `count`, when given, gets how many devices of that model there are
const Device *pick(const std::vector<Device> &devices, const Spec &s, int *count = nullptr);

// How a Writer reaches the devices: SDL's hidapi (sdl_port(), the default) or, in a test,
// pretend ones.
struct Port {
    std::function<std::vector<Device>()> list;                     // as enumerate()
    std::function<void *(const Device &)> open;                    // null = refused
    // one output report, its ID first; false = failed, with the reason in `why`
    std::function<bool(void *, const uint8_t *, size_t, std::string &why)> write;
    std::function<void(void *)> close;
};
Port sdl_port();

// Drives outputs, opening devices on first use. Not thread-safe: one owner thread.
class Writer {
public:
    Writer();                      // on sdl_port()
    explicit Writer(Port port);
    ~Writer();
    // Set one output; false when its device or field is missing (reported once on stderr)
    bool set(const Spec &s, bool on);
    void flush();                  // send the reports that changed
    void close();
private:
    struct Open {
        void *dev = nullptr;
        std::string id;                // for messages
        hid::OutputLayout layout;
        std::map<uint8_t, std::vector<uint8_t>> reports;
        std::map<uint8_t, bool> dirty;
        bool failed = false;
    };
    Open *find(const Spec &s);
    Port m_port;
    std::map<std::string, std::string> m_named;   // "vid:pid[:interface][@unit]" -> its device's path ("" = none)
    std::map<std::string, Open> m_open;           // by path: two ways to name a device share its reports
    std::vector<Device> m_devices;
    bool m_enumerated = false;
};

}  // namespace hk::hidout
