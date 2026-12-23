// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys573/link.h"
#include "sys573/session_audio.h"

#include <atomic>
#include <cstdio>
#include <thread>
#include <utility>
#include <vector>

using namespace hk::k573;

namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); ++failures; } } while (0)
constexpr int64_t quantum = 500'000'000'000'000;
constexpr int64_t us = 1'000'000'000'000;

struct Endpoint {
    SessionLink link;
    LinkTime now, armed;
    bool stopped = false, disconnected = false;
    std::vector<std::pair<SessionLink::Line, int>> received;
    void attach(bool audio) {
        link.attach([this] { return now; }, [this](LinkTime t) { armed = t; },
                    [this] { stopped = true; }, audio);
        link.in = [this](SessionLink::Line line, int state) { received.emplace_back(line, state); };
        link.on_disconnect = [this] { disconnected = true; };
    }
};

void step(Endpoint &host, Endpoint &guest, LinkTime time) {
    host.now = guest.now = time;
    std::thread h([&] { host.link.sync(); });
    guest.link.sync();
    h.join();
}

void test_three_cabinets(bool gf_first, bool backing_music) {
    Endpoint port2, port3, gf, kbm;
    bool port2_ok = false, port3_ok = false;
    std::thread h([&] {
        port2_ok = port2.link.open("session-port2-test.sock", true, quantum, true);
        if (port2_ok) port3_ok = port3.link.open("session-port3-test.sock", true, quantum, backing_music);
    });
    bool gf_ok = gf.link.open("session-port2-test.sock", false, quantum, false);
    bool kbm_ok = kbm.link.open("session-port3-test.sock", false, quantum, false);
    h.join();
    CHECK(port2_ok && port3_ok && gf_ok && kbm_ok);
    if (!(port2_ok && port3_ok && gf_ok && kbm_ok)) return;
    port2.attach(true);
    port3.attach(false);
    gf.attach(true);
    kbm.attach(backing_music);
    CHECK(gf.link.far_audio() && kbm.link.far_audio() == backing_music);

    SessionAudio mixer;
    std::vector<float> output;
    const SessionAudio::Sink sink = [&](const float *lr, int n) {
        output.insert(output.end(), lr, lr + 2 * n);
    };
    const float local[] = {0.25f, -0.25f, 0.5f, -0.5f};
    const float music[] = {0.125f, -0.125f, -0.25f, 0.25f, 0.125f, 0.125f};
    if (backing_music) {
        mixer.push(kbm.link, sink, local, 2);
        CHECK(mixer.pending_frames() == 2 && output.empty());
        port2.link.send_audio(music, 1);
        port3.link.send_audio(music, 1);
    } else {
        mixer.push(kbm.link, sink, local, 2);
        CHECK(mixer.pending_frames() == 0 && mixer.mixed_frames() == 0);
        CHECK((output == std::vector<float>{0.25f, -0.25f, 0.5f, -0.5f}));
    }

    port2.now = port3.now = gf.now = kbm.now = {0, 100 * us};
    port2.link.out(SessionLink::TXD, 0);
    port3.link.out(SessionLink::RTS, 0);
    gf.link.out(SessionLink::DTR, 0);
    kbm.link.out(SessionLink::TXD, 0);
    port2.now = port3.now = gf.now = kbm.now = {0, quantum};

    std::atomic<bool> complete{false};
    std::thread host([&] {
        port2.link.sync(&port3.link);
        complete = true;
    });
    gf.link.sync();
    CHECK(!complete);
    kbm.link.sync();
    host.join();
    CHECK(complete);
    if (backing_music) {
        float gf_mix[2]{};
        CHECK(gf.link.mix_audio(gf_mix, 1) == 1);
        CHECK(gf_mix[0] == music[0] && gf_mix[1] == music[1]);
        mixer.drain(kbm.link, sink);
        CHECK(mixer.pending_frames() == 1 && mixer.mixed_frames() == 1);
        CHECK((output == std::vector<float>{0.375f, -0.375f}));
    }
    CHECK(port2.armed.attoseconds == 600 * us && port3.armed.attoseconds == 600 * us);
    CHECK(gf.armed.attoseconds == 600 * us && kbm.armed.attoseconds == 600 * us);

    port2.now = port3.now = gf.now = kbm.now = {0, 599 * us};
    for (Endpoint *e : {&port2, &port3, &gf, &kbm}) {
        e->link.deliver();
        CHECK(e->received.empty());
    }
    port2.now = port3.now = gf.now = kbm.now = {0, 600 * us};
    for (Endpoint *e : {&port2, &port3, &gf, &kbm}) e->link.deliver();
    CHECK(port2.received.size() == 1 && port2.received[0] == std::make_pair(SessionLink::DTR, 0));
    CHECK(port3.received.size() == 1 && port3.received[0] == std::make_pair(SessionLink::TXD, 0));
    CHECK(gf.received.size() == 1 && gf.received[0] == std::make_pair(SessionLink::TXD, 0));
    CHECK(kbm.received.size() == 1 && kbm.received[0] == std::make_pair(SessionLink::RTS, 0));

    // Either port can disconnect without stopping the remaining cabinet's clock.
    Endpoint &closed_port = gf_first ? port2 : port3;
    Endpoint &closed_guest = gf_first ? gf : kbm;
    Endpoint &live_port = gf_first ? port3 : port2;
    Endpoint &live_guest = gf_first ? kbm : gf;
    closed_guest.link.close();
    live_port.now = live_guest.now = {0, 700 * us};
    live_port.link.out(SessionLink::TXD, 1);
    if (backing_music) live_port.link.send_audio(music + 2, gf_first ? 2 : 1);
    port2.now = port3.now = live_guest.now = {0, 2 * quantum};
    std::thread remaining([&] { port2.link.sync(&port3.link); });
    live_guest.link.sync();
    remaining.join();
    CHECK(!closed_port.link.is_open() && closed_port.stopped && closed_port.disconnected);
    CHECK(live_port.link.is_open() && live_guest.link.is_open() && !live_port.stopped);
    if (backing_music) {
        if (gf_first) {
            // Port 3 still receives music after GuitarFreaks disconnects.
            mixer.drain(kbm.link, sink);
            CHECK(mixer.pending_frames() == 0 && mixer.mixed_frames() == 2);
            CHECK((output == std::vector<float>{0.375f, -0.375f, 0.25f, -0.25f}));
            // One sample pair arrived before the next local chunk.
            CHECK(kbm.link.audio_available() == 1);
            mixer.push(kbm.link, sink, local, 2);
            CHECK(mixer.pending_frames() == 1 && mixer.mixed_frames() == 3);
            CHECK((output == std::vector<float>{0.375f, -0.375f, 0.25f, -0.25f,
                                               0.375f, -0.125f}));
        } else {
            // No local sample is dropped just because the cable went idle.
            mixer.drain(kbm.link, sink);
            CHECK(mixer.pending_frames() == 0 && mixer.mixed_frames() == 1);
            CHECK((output == std::vector<float>{0.375f, -0.375f, 0.5f, -0.5f}));
            float gf_mix[2]{};
            CHECK(gf.link.mix_audio(gf_mix, 1) == 1);
            CHECK(gf_mix[0] == music[2] && gf_mix[1] == music[3]);
        }
    }
    live_guest.now = {0, 1200 * us};
    live_guest.link.deliver();
    CHECK(live_guest.received.size() == 2 && live_guest.received[1] == std::make_pair(SessionLink::TXD, 1));

    live_guest.link.close();
    port2.now = port3.now = {0, 3 * quantum};
    port2.link.sync(&port3.link);
    CHECK(!live_port.link.is_open() && live_port.stopped && live_port.disconnected);
    if (backing_music && gf_first) {
        mixer.drain(kbm.link, sink);
        CHECK(mixer.pending_frames() == 0 && mixer.mixed_frames() == 3);
        CHECK((output == std::vector<float>{0.375f, -0.375f, 0.25f, -0.25f,
                                           0.375f, -0.125f, 0.5f, -0.5f}));
    }
}

void test_return_negotiation(bool host_request, bool guest_support, bool host_music) {
    Endpoint host, guest;
    bool host_ok = false;
    std::thread h([&] {
        host_ok = host.link.open("session-return-test.sock", true, quantum, host_music, host_request);
    });
    const bool guest_ok = guest.link.open("session-return-test.sock", false, quantum, false, guest_support);
    h.join();
    CHECK(host_ok && guest_ok);
    if (!(host_ok && guest_ok)) return;
    host.attach(true);
    guest.attach(true);
    const bool returning = host_request && guest_support && host_music;
    CHECK(host.link.return_audio() == returning && guest.link.return_audio() == returning);
    CHECK(host.link.far_audio() == returning && guest.link.far_audio() == host_music);
    SessionAudio mix;
    std::vector<float> played;
    const float dry[] = {0.25f, -0.25f};
    mix.push(guest.link, [&](const float *lr, int n) {
        played.insert(played.end(), lr, lr + 2 * n);
    }, dry, 1);
    step(host, guest, {0, quantum});
    CHECK(host.link.audio_available() == size_t(returning));
    if (!host_music) CHECK((played == std::vector<float>{0.25f, -0.25f}));
    host.link.close();
    guest.link.close();
}

void test_return_mix(bool gf_first, bool kbm_returns) {
    Endpoint port2, port3, gf, kbm;
    bool p2_ok = false, p3_ok = false;
    std::thread h([&] {
        p2_ok = port2.link.open("session-port2-test.sock", true, quantum, true, true);
        if (p2_ok) p3_ok = port3.link.open("session-port3-test.sock", true, quantum, true, true);
    });
    const bool gf_ok = gf.link.open("session-port2-test.sock", false, quantum, false, true);
    const bool kbm_ok = kbm.link.open("session-port3-test.sock", false, quantum, false, kbm_returns);
    h.join();
    CHECK(p2_ok && p3_ok && gf_ok && kbm_ok);
    if (!(p2_ok && p3_ok && gf_ok && kbm_ok)) return;
    port2.attach(true);
    port3.attach(kbm_returns);
    gf.attach(true);
    kbm.attach(true);
    CHECK(port2.link.return_audio() && gf.link.return_audio());
    CHECK(port3.link.return_audio() == kbm_returns && kbm.link.return_audio() == kbm_returns);

    SessionAudio gf_mix, kbm_mix;
    MsuAudio msu;
    std::vector<float> dm_out, gf_out, kbm_out;
    auto sink = [](std::vector<float> &v) -> SessionAudio::Sink {
        return [&v](const float *lr, int n) { v.insert(v.end(), lr, lr + 2 * n); };
    };
    // Host PCM already includes backing. Left/right differ, and each
    // cabinet has a distinct dry contribution (all sums exactly representable).
    const float dm[] = {0.125f, -0.125f, 0.25f, -0.25f, 0.125f, -0.125f};
    const float music[] = {0.0625f, 0.0625f, 0.0625f, 0.0625f, 0.0625f, 0.0625f};
    const float gf_dry[] = {0.25f, 0.125f, 0.125f, 0.25f, 0.25f, 0.125f};
    const float kbm_dry[] = {0.5f, 0.25f, 0.25f, 0.5f, 0.5f, 0.25f};
    msu.push(port2.link, port3.link, sink(dm_out), dm, music, 2);
    gf_mix.push(gf.link, sink(gf_out), gf_dry, 2);
    kbm_mix.push(kbm.link, sink(kbm_out), kbm_dry, 1);
    CHECK(msu.pending_frames() == 2 && gf_mix.pending_frames() == 2 && dm_out.empty());
    step(port2, gf, {0, quantum});
    step(port3, kbm, {0, quantum});
    msu.drain(port2.link, port3.link, sink(dm_out));
    CHECK(msu.pending_frames() == size_t(kbm_returns));
    CHECK(msu.received_frames(0) == (kbm_returns ? 1u : 2u));
    CHECK(msu.received_frames(1) == size_t(kbm_returns));
    // The host's reply must not be needed before dry PCM is sent.
    CHECK(gf_out.empty());
    kbm_mix.push(kbm.link, sink(kbm_out), kbm_dry + 2, 1);
    step(port2, gf, {0, 2 * quantum});
    step(port3, kbm, {0, 2 * quantum});
    msu.drain(port2.link, port3.link, sink(dm_out));
    gf_mix.drain(gf.link, sink(gf_out));
    kbm_mix.drain(kbm.link, sink(kbm_out));
    step(port2, gf, {0, 3 * quantum});
    step(port3, kbm, {0, 3 * quantum});
    gf_mix.drain(gf.link, sink(gf_out));
    kbm_mix.drain(kbm.link, sink(kbm_out));
    CHECK(msu.pending_frames() == 0 && gf_mix.pending_frames() == 0 && kbm_mix.pending_frames() == 0);
    CHECK(port2.link.audio_available() == 0 && port3.link.audio_available() == 0);
    CHECK(msu.received_frames(0) == 2 && msu.received_frames(1) == (kbm_returns ? 2u : 0u));
    CHECK(msu.input_peak(0) == 0.25f && msu.input_peak(1) == (kbm_returns ? 0.5f : 0.0f));
    for (size_t i = 0; i < 4; i++) {
        const float all = dm[i] + gf_dry[i] + (kbm_returns ? kbm_dry[i] : 0.0f);
        if (dm_out.size() == 4 && gf_out.size() == 4 && kbm_out.size() == 4) {
            CHECK(dm_out[i] == all);
            CHECK(gf_out[i] == all);
            CHECK(kbm_out[i] == (kbm_returns ? all : kbm_dry[i] + music[i]));
        } else CHECK(false);
    }

    // Either disconnect leaves the other port's mix aligned. No abandoned
    // local frames remain queued, and received audio is never sent back.
    Endpoint &closed_port = gf_first ? port2 : port3;
    Endpoint &closed_guest = gf_first ? gf : kbm;
    Endpoint &live_port = gf_first ? port3 : port2;
    Endpoint &live_guest = gf_first ? kbm : gf;
    SessionAudio &live_mix = gf_first ? kbm_mix : gf_mix;
    auto &live_out = gf_first ? kbm_out : gf_out;
    const float *live_dry = gf_first ? kbm_dry + 4 : gf_dry + 4;
    closed_guest.link.close();
    closed_port.link.sync();
    CHECK(!closed_port.link.is_open());
    msu.push(port2.link, port3.link, sink(dm_out), dm + 4, music + 4, 1);
    live_mix.push(live_guest.link, sink(live_out), live_dry, 1);
    step(live_port, live_guest, {0, 4 * quantum});
    msu.drain(port2.link, port3.link, sink(dm_out));
    step(live_port, live_guest, {0, 5 * quantum});
    live_mix.drain(live_guest.link, sink(live_out));
    CHECK(msu.pending_frames() == 0 && live_mix.pending_frames() == 0);
    CHECK(dm_out.size() == 6 && live_out.size() == 6);
    if (dm_out.size() == 6 && live_out.size() == 6) {
        const bool returning = live_port.link.return_audio();
        for (size_t i = 0; i < 2; i++) {
            CHECK(dm_out[4 + i] == dm[4 + i] + (returning ? live_dry[i] : 0.0f));
            CHECK(live_out[4 + i] == live_dry[i] + (returning ? dm[4 + i] : music[4 + i]));
        }
    }
    // Disconnect with another local chunk waiting for a returning peer.
    msu.push(port2.link, port3.link, sink(dm_out), dm, music, 1);
    live_mix.push(live_guest.link, sink(live_out), live_dry, 1);
    live_guest.link.close();
    live_port.link.sync();
    CHECK(!live_port.link.is_open());
    msu.drain(port2.link, port3.link, sink(dm_out));
    live_mix.drain(live_guest.link, sink(live_out));
    CHECK(msu.pending_frames() == 0 && live_mix.pending_frames() == 0);
    CHECK(dm_out.size() == 8 && live_out.size() == 8);
    if (dm_out.size() == 8 && live_out.size() == 8) {
        CHECK(dm_out[6] == dm[0] && dm_out[7] == dm[1]);
        CHECK(live_out[6] == live_dry[0] && live_out[7] == live_dry[1]);
    }
}


void test_group_return_mix(bool kbm_returns) {
    using R = MsuReturnRoutes;
    CHECK(R::from_groups({0, 0, 0, 0}) == 0);
    CHECK(R::from_groups({3, 0, 0, 0}) == R::host_port2);
    CHECK(R::from_groups({5, 0, 0, 0}) == R::host_port3);
    CHECK(R::from_groups({7, 0, 0, 0}) == R::all);
    CHECK(R::from_groups({0, 6, 0, 0}) == R::port2_port3);
    CHECK(R::from_groups({9, 0, 0, 0}) == 0);
    CHECK(R::from_groups({3, 0, 12, 0}) == R::host_port2);

    Endpoint port2, port3, gf, kbm;
    bool p2_ok = false, p3_ok = false;
    std::thread h([&] {
        p2_ok = port2.link.open("session-port2-test.sock", true, quantum, true, true);
        if (p2_ok) p3_ok = port3.link.open("session-port3-test.sock", true, quantum, true, true);
    });
    const bool gf_ok = gf.link.open("session-port2-test.sock", false, quantum, false, true);
    const bool kbm_ok = kbm.link.open("session-port3-test.sock", false, quantum, false, kbm_returns);
    h.join();
    CHECK(p2_ok && p3_ok && gf_ok && kbm_ok);
    if (!(p2_ok && p3_ok && gf_ok && kbm_ok)) return;
    port2.attach(true);
    port3.attach(kbm_returns);
    gf.attach(true);
    kbm.attach(true);
    CHECK(gf.link.return_audio() && kbm.link.return_audio() == kbm_returns);

    MsuAudio msu(true);
    SessionAudio gf_mix, kbm_mix;
    std::vector<float> dm_out, gf_out, kbm_out;
    auto sink = [](std::vector<float> &v) -> SessionAudio::Sink {
        return [&v](const float *lr, int n) { v.insert(v.end(), lr, lr + 2 * n); };
    };
    constexpr size_t count = 6;
    const uint8_t routes[count] = {0, R::host_port2, R::host_port3, R::all, R::port2_port3, 0};
    // Distinct signed stereo frames catch incorrect queue offsets and feedback.
    float dm[2 * count], music[2 * count], gf_dry[2 * count], kbm_dry[2 * count];
    for (size_t i = 0; i < 2 * count; ++i) {
        const float sample = static_cast<float>(i + 1) / 128.0f;
        music[i] = sample;
        dm[i] = music[i] + 0.125f;
        gf_dry[i] = -sample - 0.25f;
        kbm_dry[i] = sample + 0.375f;
    }
    // Queue every group change before any guest audio arrives, then drain
    // across the changes in two unequal pieces.
    for (size_t i = 0; i < count; ++i)
        msu.push(port2.link, port3.link, sink(dm_out), dm + 2 * i, music + 2 * i, 1, routes[i]);
    gf_mix.push(gf.link, sink(gf_out), gf_dry, static_cast<int>(count));
    kbm_mix.push(kbm.link, sink(kbm_out), kbm_dry, 2);
    CHECK(msu.pending_frames() == count && dm_out.empty());
    step(port2, gf, {0, quantum});
    step(port3, kbm, {0, quantum});
    msu.drain(port2.link, port3.link, sink(dm_out));
    CHECK(msu.pending_frames() == (kbm_returns ? count - 2 : 0));
    kbm_mix.push(kbm.link, sink(kbm_out), kbm_dry + 4, static_cast<int>(count - 2));
    step(port2, gf, {0, 2 * quantum});
    step(port3, kbm, {0, 2 * quantum});
    msu.drain(port2.link, port3.link, sink(dm_out));
    step(port2, gf, {0, 3 * quantum});
    step(port3, kbm, {0, 3 * quantum});
    gf_mix.drain(gf.link, sink(gf_out));
    kbm_mix.drain(kbm.link, sink(kbm_out));

    CHECK(msu.pending_frames() == 0 && gf_mix.pending_frames() == 0 && kbm_mix.pending_frames() == 0);
    CHECK(msu.received_frames(0) == count && msu.received_frames(1) == (kbm_returns ? count : 0));
    CHECK(port2.link.audio_available() == 0 && port3.link.audio_available() == 0);
    CHECK((msu.group_frames() == std::array<uint64_t, 8>{2, 1, 1, 0, 1, 0, 0, 1}));
    CHECK(dm_out.size() == 2 * count && gf_out.size() == 2 * count && kbm_out.size() == 2 * count);
    if (dm_out.size() == 2 * count && gf_out.size() == 2 * count && kbm_out.size() == 2 * count) {
        for (size_t i = 0; i < 2 * count; ++i) {
            const size_t f = i / 2;
            const bool dm_gf = f == 1 || f == 3;
            const bool dm_kbm = kbm_returns && (f == 2 || f == 3);
            const bool gf_kbm = kbm_returns && (f == 3 || f == 4);
            CHECK(dm_out[i] == dm[i] + (dm_gf ? gf_dry[i] : 0) + (dm_kbm ? kbm_dry[i] : 0));
            CHECK(gf_out[i] == (dm_gf ? dm[i] : music[i]) + (gf_kbm ? kbm_dry[i] : 0) + gf_dry[i]);
            CHECK(kbm_out[i] == (dm_kbm ? dm[i] : music[i]) + (gf_kbm ? gf_dry[i] : 0) + kbm_dry[i]);
        }
    }

    // Keep a queued non-group frame while port 3 disconnects.
    msu.push(port2.link, port3.link, sink(dm_out), dm, music, 1, 0);
    gf_mix.push(gf.link, sink(gf_out), gf_dry, 1);
    kbm.link.close();
    port3.link.sync();
    step(port2, gf, {0, 4 * quantum});
    msu.drain(port2.link, port3.link, sink(dm_out));
    step(port2, gf, {0, 5 * quantum});
    gf_mix.drain(gf.link, sink(gf_out));
    CHECK(msu.pending_frames() == 0 && gf_mix.pending_frames() == 0);
    CHECK(dm_out.size() == 2 * count + 2 && gf_out.size() == 2 * count + 2);
    if (dm_out.size() == 2 * count + 2 && gf_out.size() == 2 * count + 2)
        for (size_t i = 0; i < 2; ++i) {
            CHECK(dm_out[2 * count + i] == dm[i]);
            CHECK(gf_out[2 * count + i] == gf_dry[i] + music[i]);
        }

    // A final disconnect can leave pending host samples but no music buffer
    // for the next chunk. Deliver the pending and new local audio in order.
    msu.push(port2.link, port3.link, sink(dm_out), dm + 2, music + 2, 1, R::all);
    gf.link.close();
    port2.link.sync();
    msu.push(port2.link, port3.link, sink(dm_out), dm + 4, nullptr, 1, 0);
    CHECK(msu.pending_frames() == 0);
    CHECK(dm_out.size() == 2 * count + 6);
    if (dm_out.size() == 2 * count + 6)
        for (size_t i = 0; i < 4; ++i) CHECK(dm_out[2 * count + 2 + i] == dm[2 + i]);
}

}

int main() {
    Endpoint host, guest;
    bool host_ok = false;
    std::thread h([&] { host_ok = host.link.open("session-link-test.sock", true, quantum, true); });
    const bool guest_ok = guest.link.open("session-link-test.sock", false, quantum, true);
    h.join();
    CHECK(host_ok && guest_ok);
    if (!(host_ok && guest_ok)) return 1;
    host.attach(true);
    guest.attach(false);
    CHECK(host.link.far_audio() && guest.link.far_audio());

    // One quantum of cable delay, including a carry into the next second.
    host.now = guest.now = {0, LinkTime::SECOND - 100 * us};
    host.link.out(SessionLink::TXD, 0);
    host.link.out(SessionLink::RTS, 0);
    guest.link.out(SessionLink::DTR, 0);
    const float audio[] = {0.25f, -0.25f, 0.5f, -0.5f};
    host.link.send_audio(audio, 2);
    guest.link.send_audio(audio, 2);
    step(host, guest, {1, 0});
    CHECK(host.armed.seconds == 1 && host.armed.attoseconds == 400 * us);
    CHECK(guest.armed.seconds == 1 && guest.armed.attoseconds == 400 * us);
    CHECK(host.link.audio_available() == 2);
    CHECK(guest.link.audio_available() == 0);
    float mixed[4]{};
    CHECK(host.link.mix_audio(mixed, 2) == 2);
    for (unsigned i = 0; i < 4; ++i) CHECK(mixed[i] == audio[i]);

    host.now = guest.now = {1, 399 * us};
    host.link.deliver();
    guest.link.deliver();
    CHECK(host.received.empty() && guest.received.empty());
    host.now = guest.now = {1, 400 * us};
    host.link.deliver();
    guest.link.deliver();
    CHECK(host.received.size() == 1 && host.received[0].first == SessionLink::DTR && host.received[0].second == 0);
    CHECK(guest.received.size() == 2 && guest.received[0].first == SessionLink::TXD && guest.received[1].first == SessionLink::RTS);

    // A change stamped exactly at a boundary belongs to the next step. Keep repeated TXD bits.
    host.now = guest.now = {1, 500 * us};
    host.link.out(SessionLink::TXD, 1);
    host.link.out(SessionLink::TXD, 1);
    step(host, guest, {1, 500 * us});
    CHECK(host.link.is_open() && guest.link.is_open());
    guest.now = {1, 999 * us};
    guest.link.deliver();
    CHECK(guest.received.size() == 2);
    step(host, guest, {1, 1'000 * us});
    CHECK(guest.armed.seconds == 1 && guest.armed.attoseconds == 1'000 * us);
    guest.link.deliver();
    CHECK(guest.received.size() == 4 && guest.received[2].second == 1 && guest.received[3].second == 1);

    // A late receiver can opt to take each due edge separately. Re-arm at
    // the next original deadline, even though both are already due.
    host.now = {1, 1'100 * us};
    host.link.out(SessionLink::TXD, 0);
    host.now = {1, 1'110 * us};
    host.link.out(SessionLink::TXD, 1);
    step(host, guest, {1, 1'500 * us});
    CHECK(guest.armed.seconds == 1 && guest.armed.attoseconds == 1'600 * us);
    guest.now = {1, 1'620 * us};
    guest.link.deliver(true);
    CHECK(guest.received.size() == 5 && guest.received[4].second == 0);
    CHECK(guest.armed.seconds == 1 && guest.armed.attoseconds == 1'610 * us);
    guest.link.deliver(true);
    CHECK(guest.received.size() == 6 && guest.received[5].second == 1);

    // Late TX callbacks retain their original wire time, even when a
    // modem-control write has already been queued at a later time.
    host.now = {1, 1'900 * us};
    host.link.out(SessionLink::DTR, 0);
    host.now = {1, 2'050 * us};
    host.link.out(SessionLink::RTS, 1);
    host.link.out_at(SessionLink::TXD, 0, {1, 1'700 * us});
    host.link.out_at(SessionLink::TXD, 1, {1, 1'710 * us});
    guest.now = {1, 2'000 * us};
    std::thread late([&] { host.link.sync_at({1, 2'000 * us}); });
    guest.link.sync();
    late.join();
    CHECK(guest.armed.seconds == 1 && guest.armed.attoseconds == 2'200 * us);
    guest.now = {1, 2'450 * us};
    guest.link.deliver();
    CHECK(guest.received.size() == 9);
    if (guest.received.size() == 9) {
        CHECK(guest.received[6] == std::make_pair(SessionLink::TXD, 0));
        CHECK(guest.received[7] == std::make_pair(SessionLink::TXD, 1));
        CHECK(guest.received[8] == std::make_pair(SessionLink::DTR, 0));
    }
    // A write made after the scheduled exchange boundary waits for the
    // next exchange, even though the host's poll was already past it.
    step(host, guest, {1, 2'500 * us});
    CHECK(guest.armed.seconds == 1 && guest.armed.attoseconds == 2'550 * us);
    guest.now = {1, 2'550 * us};
    guest.link.deliver();
    CHECK(guest.received.size() == 10 && guest.received[9] == std::make_pair(SessionLink::RTS, 1));

    guest.link.close();
    CHECK(guest.stopped && !guest.link.is_open());
    host.now = {1, 3'000 * us};
    host.link.sync();
    CHECK(host.stopped && !host.link.is_open());
    test_three_cabinets(true, false);
    test_three_cabinets(false, false);
    test_three_cabinets(true, true);
    test_three_cabinets(false, true);
    test_return_negotiation(false, true, true);
    test_return_negotiation(true, false, true);
    test_return_negotiation(true, true, false);
    test_return_negotiation(true, true, true);
    test_return_mix(true, true);
    test_return_mix(false, true);
    test_return_mix(true, false);
    test_return_mix(false, false);
    test_group_return_mix(true);
    test_group_return_mix(false);
    printf("Session cable: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
