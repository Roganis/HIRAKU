// SPDX-License-Identifier: GPL-3.0-or-later
#include "emu.h"
#include "sys573/link.h"

namespace hk::k573 {

bool SessionLink::open(const std::string &where, bool host, attotime quantum, bool audio, bool return_audio) {
    return open(where, host, int64_t(quantum.as_attoseconds()), audio, return_audio);
}

void SessionLink::attach(running_machine &m, SessionLink *port3) {
    if (!is_open()) return;
    // Both exchanges finish before the host's device scheduler advances.
    auto *sync_timer = m.alloc_timer([this, port3](s32) { sync(port3); });
    auto attach_peer = [&](SessionLink &link, bool audio) {
        auto *deliver_timer = m.alloc_timer([&link](s32) { link.deliver(); });
        link.attach([&m] {
            const attotime t = m.time();
            return LinkTime{t.seconds(), t.attoseconds()};
        }, [&m, deliver_timer](LinkTime t) {
            const attotime at(t.seconds, t.attoseconds), now = m.time();
            deliver_timer->adjust(at > now ? at - now : attotime::zero);
        }, [this, port3, sync_timer, deliver_timer] {
            if (port3) deliver_timer->adjust(attotime::never);
            if (!is_open() && (!port3 || !port3->is_open()))
                sync_timer->adjust(attotime::never);
        }, audio);
    };
    attach_peer(*this, true);
    if (port3) attach_peer(*port3, port3->return_audio());
    const attotime quantum(0, m_quantum);
    sync_timer->adjust(quantum, 0, quantum);
}

}  // namespace hk::k573
