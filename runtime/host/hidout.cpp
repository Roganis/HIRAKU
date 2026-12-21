// SPDX-License-Identifier: GPL-3.0-or-later
#include "hidout.h"

#include <SDL3/SDL.h>

#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef __linux__
#include <climits>
#include <cstdlib>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <tuple>

namespace hk::hidout {

namespace {

std::string narrow(const wchar_t *w) {
    std::string s;
    if (!w) return s;
    for (; *w; w++) s += *w < 0x80 ? (char)*w : '?';
    return s;
}

std::string make_id(uint16_t vid, uint16_t pid, int iface, int unit) {
    char b[48];
    int n = iface >= 0 ? snprintf(b, sizeof b, "%04x:%04x:%d", vid, pid, iface) : snprintf(b, sizeof b, "%04x:%04x", vid, pid);
    if (unit > 1) snprintf(b + n, sizeof b - (size_t)n, "@%d", unit);
    return b;
}

// The order "@n" counts the devices of one model in
bool before(const Device &a, const Device &b) {
    return std::tie(a.serial, a.place, a.path) < std::tie(b.serial, b.place, b.path);
}

// Where a device is plugged in. Linux: the hidraw node's place in sysfs, which starts with its
// USB port's (.../usb1/1-2/1-2:1.0/...) and so stays while the controller stays in its port,
// when /dev/hidrawN's number goes by the order they were plugged in. Elsewhere the system's
// path (Windows': the device's instance, its port's unless it has a serial number).
std::string place_of(const std::string &path) {
#ifdef __linux__
    if (path.rfind("/dev/", 0) == 0) {
        char real[PATH_MAX];
        if (realpath(("/sys/class/hidraw/" + path.substr(5)).c_str(), real)) return real;
    }
#endif
    return path;
}

bool read_layout(SDL_hid_device *dev, hid::OutputLayout &out) {
    unsigned char desc[4096];
    int n = SDL_hid_get_report_descriptor(dev, desc, sizeof desc);
    if (n <= 0) return false;
    out = hid::parse_outputs(desc, (size_t)n);
    return true;
}

// Linux: the descriptor is readable in sysfs without opening (or being allowed to open) the device
bool read_layout_sysfs(const std::string &path, hid::OutputLayout &out) {
    if (path.rfind("/dev/", 0) != 0) return false;
    std::ifstream in("/sys/class/hidraw/" + path.substr(5) + "/device/report_descriptor", std::ios::binary);
    if (!in) return false;
    std::string d((std::istreambuf_iterator<char>(in)), {});
    if (d.empty()) return false;
    out = hid::parse_outputs((const uint8_t *)d.data(), d.size());
    return true;
}

bool has_lights(const hid::OutputLayout &l) {
    for (size_t k = 0; k < l.fields.size(); k++)
        if (hid::light_like(l, k)) return true;
    return false;
}

}  // namespace

std::vector<Device> enumerate() {
    std::vector<Device> out;
    SDL_SetHint(SDL_HINT_HIDAPI_ENUMERATE_ONLY_CONTROLLERS, "0");   // LED boards are not game controllers
    if (SDL_hid_init() != 0) return out;
    std::set<std::string> seen;
    SDL_hid_device_info *list = SDL_hid_enumerate(0, 0);
    for (auto *e = list; e; e = e->next) {
        if (!e->path || !seen.insert(e->path).second) continue;   // one entry per top-level collection
        Device d;
        d.path = e->path;
        d.vid = e->vendor_id;
        d.pid = e->product_id;
        d.interface = e->interface_number;
        d.serial = narrow(e->serial_number);
        d.place = place_of(d.path);
        d.id = make_id(d.vid, d.pid, d.interface, 1);
        std::string man = narrow(e->manufacturer_string), prod = narrow(e->product_string);
        d.name = man.empty() ? prod : prod.empty() ? man : (prod.rfind(man, 0) == 0 ? prod : man + " " + prod);
        if (d.name.empty()) d.name = "HID device " + d.id;
        if (read_layout_sysfs(d.path, d.layout)) {
#ifndef _WIN32   // (sysfs: Linux's; MSVC has no unistd.h)
            if (access(d.path.c_str(), R_OK | W_OK) != 0) d.error = "no permission to open " + d.path;
#endif
        } else if (SDL_hid_device *dev = SDL_hid_open_path(e->path)) {
            if (!read_layout(dev, d.layout)) d.error = "cannot read its report descriptor";
            SDL_hid_close(dev);
        } else {
            continue;   // cannot tell whether it has outputs
        }
        if (!has_lights(d.layout)) continue;   // keyboards' lock LEDs, data channels: nothing to light
        out.push_back(std::move(d));
    }
    SDL_hid_free_enumeration(list);
    number(out);
    return out;
}

void number(std::vector<Device> &devices) {
    for (auto &d : devices) {
        d.unit = 1;
        d.of = 0;
        for (auto &o : devices) {
            if (o.vid != d.vid || o.pid != d.pid || o.interface != d.interface) continue;
            d.of++;
            if (before(o, d)) d.unit++;
        }
        d.id = make_id(d.vid, d.pid, d.interface, d.unit);
    }
}

const Device *pick(const std::vector<Device> &devices, const Spec &s, int *count) {
    std::vector<const Device *> named;
    for (auto &d : devices)
        if (d.vid == s.vid && d.pid == s.pid && (s.interface < 0 || d.interface == s.interface)) named.push_back(&d);
    std::sort(named.begin(), named.end(), [](const Device *a, const Device *b) { return before(*a, *b); });
    if (count) *count = (int)named.size();
    return s.unit >= 1 && s.unit <= (int)named.size() ? named[(size_t)s.unit - 1] : nullptr;
}

// hid:<vid>:<pid>[:<interface>][@<unit>]/<field>
bool parse_spec(const std::string &s, Spec &out) {
    const char *p = s.c_str();
    if (strncmp(p, "hid:", 4) != 0) return false;
    p += 4;
    auto num = [&p](int base, long lo, long hi, long &v) {
        if (!(base == 16 ? isxdigit((unsigned char)*p) : isdigit((unsigned char)*p) || (*p == '-' && lo < 0))) return false;
        char *end;
        v = strtol(p, &end, base);
        if (end == p || v < lo || v > hi) return false;
        p = end;
        return true;
    };
    long vid, pid, iface = -1, unit = 1, field;
    if (!num(16, 0, 0xffff, vid) || *p++ != ':' || !num(16, 0, 0xffff, pid)) return false;
    if (*p == ':' && (p++, !num(10, -1, 255, iface))) return false;
    if (*p == '@' && (p++, !num(10, 1, 999, unit))) return false;
    if (*p++ != '/' || !num(10, 0, 65535, field)) return false;
    while (isspace((unsigned char)*p)) p++;
    if (*p) return false;
    out = {(uint16_t)vid, (uint16_t)pid, (int)iface, (int)unit, (int)field};
    return true;
}

std::string format_spec(const Device &d, int field) { return "hid:" + d.id + "/" + std::to_string(field); }

std::string shown_name(const Device &d) { return d.of > 1 ? d.name + " #" + std::to_string(d.unit) : d.name; }

std::string field_label(const Device &d, int field) {
    if (field < 0 || field >= (int)d.layout.fields.size()) return std::to_string(field) + ": (missing)";
    auto &f = d.layout.fields[field];
    std::string s = std::to_string(field) + ": " + hid::usage_name(f.usage_page, f.usage);
    if (f.report_id) s += " (report " + std::to_string(f.report_id) + ")";
    if (f.bit_size > 1) s += " [" + std::to_string(f.logical_min) + ".." + std::to_string(f.logical_max) + "]";
    return s;
}

Port sdl_port() {
    Port p;
    p.list = enumerate;
    p.open = [](const Device &d) -> void * { return SDL_hid_open_path(d.path.c_str()); };
    p.write = [](void *dev, const uint8_t *data, size_t n, std::string &why) {
        if (SDL_hid_write((SDL_hid_device *)dev, data, n) >= 0) return true;
        why = SDL_GetError();
        return false;
    };
    p.close = [](void *dev) { SDL_hid_close((SDL_hid_device *)dev); };
    return p;
}

Writer::Writer() : Writer(sdl_port()) {}
Writer::Writer(Port port) : m_port(std::move(port)) {}
Writer::~Writer() { close(); }

Writer::Open *Writer::find(const Spec &s) {
    const std::string key = make_id(s.vid, s.pid, s.interface, s.unit);
    if (auto it = m_named.find(key); it != m_named.end()) {
        auto o = m_open.find(it->second);
        return o == m_open.end() || o->second.failed ? nullptr : &o->second;
    }
    std::string &path = m_named[key];   // "" unless a device answers to the name
    if (!m_enumerated) {
        m_devices = m_port.list();
        m_enumerated = true;
    }
    int count = 0;
    const Device *d = pick(m_devices, s, &count);
    if (!d) {
        if (count) fprintf(stderr, "lights: no HID device %s: %d of that model with outputs\n", key.c_str(), count);
        else fprintf(stderr, "lights: no HID device %s with outputs\n", key.c_str());
        return nullptr;
    }
    if (!d->error.empty()) {
        fprintf(stderr, "lights: %s: %s\n", key.c_str(), d->error.c_str());
        return nullptr;
    }
    path = d->path;
    if (auto o = m_open.find(path); o != m_open.end()) return o->second.failed ? nullptr : &o->second;   // named another way before
    Open &o = m_open[path];
    o.id = key;
    o.failed = true;
    o.dev = m_port.open(*d);
    if (!o.dev) {
        fprintf(stderr, "lights: cannot open HID device %s\n", key.c_str());
        return nullptr;
    }
    o.layout = d->layout;
    for (auto &[id, n] : o.layout.report_bytes) {
        o.reports[id].assign(n, 0);
        o.dirty[id] = true;   // the first flush sends every report: no stale LEDs from before
    }
    o.failed = false;
    // (with several of a model, the lines say which each name went to: "@2" is the second's)
    if (count > 1)
        fprintf(stderr, "lights: %s = %s (%zu outputs), device %d of %d of its model\n", key.c_str(), d->name.c_str(),
                o.layout.fields.size(), s.unit, count);
    else
        fprintf(stderr, "lights: %s = %s (%zu outputs)\n", key.c_str(), d->name.c_str(), o.layout.fields.size());
    return &o;
}

bool Writer::set(const Spec &s, bool on) {
    Open *o = find(s);
    if (!o) return false;
    if (s.field < 0 || s.field >= (int)o->layout.fields.size()) return false;
    auto &f = o->layout.fields[s.field];
    auto &data = o->reports[f.report_id];
    std::vector<uint8_t> before = data;
    hid::set_field(data, f, on ? hid::field_on(f) : hid::field_off(f));
    if (data != before) o->dirty[f.report_id] = true;
    return true;
}

void Writer::flush() {
    for (auto &[path, o] : m_open) {
        if (o.failed || !o.dev) continue;
        for (auto &[id, data] : o.reports) {
            if (!o.dirty[id]) continue;
            o.dirty[id] = false;
            std::vector<uint8_t> buf(1 + data.size());
            buf[0] = id;   // report ID, or 0 for devices without them
            memcpy(buf.data() + 1, data.data(), data.size());
            std::string why;
            if (!m_port.write(o.dev, buf.data(), buf.size(), why)) {
                fprintf(stderr, "lights: writing to %s failed: %s\n", o.id.c_str(), why.c_str());
                m_port.close(o.dev);
                o.dev = nullptr;
                o.failed = true;
                break;
            }
        }
    }
}

void Writer::close() {
    for (auto &[path, o] : m_open)
        if (o.dev) m_port.close(o.dev);
    m_open.clear();
    m_named.clear();
    m_enumerated = false;   // the next use looks again: a controller plugged in since is found
}

}  // namespace hk::hidout
