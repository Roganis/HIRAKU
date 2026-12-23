// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "sys573/link.h"

#include <algorithm>
#include <array>
#include <functional>
#include <cmath>
#include <cstdio>
#include <vector>

namespace hk::k573 {

// Both streams start before emulation runs and carry 44.1 kHz stereo, including
// silence. The MSU decoders make their samples in larger chunks than Firebeat.
// Keep the completed local mix until the corresponding MSU samples arrive.
class SessionAudio {
public:
    using Sink = std::function<void(const float *, int)>;

    void push(SessionLink &link, const Sink &sink, const float *lr, int frames) {
        // Send only this cabinet's dry PCM, before waiting for the host mix.
        if (link.return_audio()) link.send_audio(lr, size_t(frames));
        if (!link.is_open() || !link.far_audio()) {
            drain(link, sink);
            sink(lr, frames);
            return;
        }
        m_pending.insert(m_pending.end(), lr, lr + 2 * size_t(frames));
        m_peak = std::max(m_peak, m_pending.size() / 2);
        if (link.return_audio() && pending_frames() > SessionLink::MAX_AUDIO_FRAMES) {
            fprintf(stderr, "session: local return audio backlog; closing cable\n");
            link.close();
        }
        drain(link, sink);
    }

    void drain(SessionLink &link, const Sink &sink) {
        size_t n = m_pending.size() / 2;
        if (!n) return;
        if (link.is_open() && link.far_audio()) {
            n = std::min(n, link.audio_available());
            if (!n) return;
            link.mix_audio(m_pending.data(), n);
            m_mixed += n;
        }
        // After a disconnect, hand on the remaining local samples without the unit.
        sink(m_pending.data(), static_cast<int>(n));
        m_pending.erase(m_pending.begin(), m_pending.begin() + 2 * static_cast<ptrdiff_t>(n));
    }

    size_t pending_frames() const { return m_pending.size() / 2; }
    uint64_t mixed_frames() const { return m_mixed; }
    size_t peak_frames() const { return m_peak; }

private:
    std::vector<float> m_pending;
    uint64_t m_mixed = 0;
    size_t m_peak = 0;
};

// Experimental dry PCM sharing uses the serial IRQ order as the candidate
// slot-to-port mapping: host, port 2, port 3. Backing music remains unchanged.
struct MsuReturnRoutes {
    static constexpr uint8_t host_port2 = 1;
    static constexpr uint8_t host_port3 = 2;
    static constexpr uint8_t port2_port3 = 4;
    static constexpr uint8_t all = host_port2 | host_port3 | port2_port3;

    static constexpr uint8_t from_groups(const std::array<uint8_t, 4> &groups) {
        uint8_t routes = 0;
        for (uint8_t group : groups) {
            if ((group & 0x3) == 0x3) routes |= host_port2;
            if ((group & 0x5) == 0x5) routes |= host_port3;
            if ((group & 0x6) == 0x6) routes |= port2_port3;
        }
        return routes;
    }
};

// Experimental line-level mix-minus: never send a cabinet its own PCM.
// Actual MSU input gains and physical mixer routing are not known.
class MsuAudio {
public:
    using Sink = SessionAudio::Sink;

    explicit MsuAudio(bool group_routing = false) : m_group_routing(group_routing) {}
    bool group_routing() const { return m_group_routing; }

    void push(SessionLink &port2, SessionLink &port3, const Sink &sink,
              const float *lr, const float *music, size_t frames,
              uint8_t routes = MsuReturnRoutes::all) {
        // A legacy peer still gets exactly the unit's backing mix.
        for (SessionLink *port : {&port2, &port3})
            if (port->is_open() && !port->return_audio()) port->send_audio(music, frames);
        if (!active(port2) && !active(port3)) {
            if (m_group_routing) drain(port2, port3, sink);
            if (m_pending.empty()) {
                sink(lr, static_cast<int>(frames));
                return;
            }
        }
        m_pending.insert(m_pending.end(), lr, lr + 2 * frames);
        if (m_group_routing) {
            // Preserve the decision for this host chunk across delayed returns.
            m_music.insert(m_music.end(), music, music + 2 * frames);
            m_routes.insert(m_routes.end(), frames, routes & MsuReturnRoutes::all);
        }
        m_peak = std::max(m_peak, m_pending.size() / 2);
        if (m_pending.size() / 2 > SessionLink::MAX_AUDIO_FRAMES) {
            fprintf(stderr, "session: MSU return audio backlog; closing returning cables\n");
            for (SessionLink *port : {&port2, &port3})
                if (active(*port)) port->close();
        }
        drain(port2, port3, sink);
    }

    void drain(SessionLink &port2, SessionLink &port3, const Sink &sink) {
        SessionLink *ports[] = {&port2, &port3};
        const bool returning[] = {active(port2), active(port3)};
        size_t n = m_pending.size() / 2;
        for (int p = 0; p < 2; p++)
            if (returning[p]) n = std::min(n, ports[p]->audio_available());
        if (!n) return;
        std::vector<float> remote[2];
        for (int p = 0; p < 2; p++) {
            if (!returning[p]) continue;
            remote[p].resize(2 * n);
            ports[p]->mix_audio(remote[p].data(), n);
            m_received[p] += n;
            for (float v : remote[p]) m_input_peak[p] = std::max(m_input_peak[p], std::fabs(v));
        }
        for (int p = 0; p < 2; p++) {
            if (!returning[p]) continue;
            const int other = 1 - p;
            if (m_group_routing) {
                std::vector<float> lr(2 * n);
                const uint8_t host_route = p == 0 ? MsuReturnRoutes::host_port2 : MsuReturnRoutes::host_port3;
                for (size_t i = 0; i < lr.size(); ++i) {
                    const uint8_t routes = m_routes[i / 2];
                    lr[i] = (routes & host_route) ? m_pending[i] : m_music[i];
                    if (returning[other] && (routes & MsuReturnRoutes::port2_port3))
                        lr[i] += remote[other][i];
                }
                ports[p]->send_audio(lr.data(), n);
            } else if (returning[other]) {
                std::vector<float> lr(m_pending.begin(), m_pending.begin() + 2 * n);
                for (size_t i = 0; i < lr.size(); i++) lr[i] += remote[other][i];
                ports[p]->send_audio(lr.data(), n);
            } else {
                ports[p]->send_audio(m_pending.data(), n);
            }
        }
        for (int p = 0; p < 2; p++) {
            if (!returning[p]) continue;
            const uint8_t host_route = p == 0 ? MsuReturnRoutes::host_port2 : MsuReturnRoutes::host_port3;
            if (m_group_routing) {
                for (size_t i = 0; i < 2 * n; ++i)
                    if (m_routes[i / 2] & host_route) m_pending[i] += remote[p][i];
            } else {
                for (size_t i = 0; i < 2 * n; ++i) m_pending[i] += remote[p][i];
            }
        }
        if (m_group_routing) {
            for (size_t i = 0; i < n; ++i) ++m_group_frames[m_routes[i]];
            m_music.erase(m_music.begin(), m_music.begin() + 2 * n);
            m_routes.erase(m_routes.begin(), m_routes.begin() + n);
        }
        sink(m_pending.data(), static_cast<int>(n));
        m_pending.erase(m_pending.begin(), m_pending.begin() + 2 * n);
    }

    size_t pending_frames() const { return m_pending.size() / 2; }
    size_t peak_frames() const { return m_peak; }
    uint64_t received_frames(int port) const { return m_received[port]; }
    float input_peak(int port) const { return m_input_peak[port]; }
    const std::array<uint64_t, 8> &group_frames() const { return m_group_frames; }

private:
    static bool active(const SessionLink &port) { return port.is_open() && port.return_audio(); }
    bool m_group_routing;
    std::vector<float> m_pending;
    std::vector<float> m_music;
    std::vector<uint8_t> m_routes;
    std::array<uint64_t, 8> m_group_frames{};
    size_t m_peak = 0;
    uint64_t m_received[2]{};
    float m_input_peak[2]{};
};

}  // namespace hk::k573
