// SPDX-License-Identifier: GPL-3.0-or-later
// FireBeat's PC16552 COM channels. UART line levels use the RS-232 callbacks'
// convention: TXD/RXD mark is 1, modem control is asserted low.
#pragma once

#include "../core/sched.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>

namespace hk::fb {

class ComUart {
public:
    explicit ComUart(const std::string &name, uint32_t clock = 19'660'800)
        : clock_(clock), tx_timer_(name + "-tx", [this] { tx_step(); }),
          rx_timer_(name + "-rx", [this] { rx_sample(); }),
          timeout_timer_(name + "-timeout", [this] {
              rx_timeout_ = true;
              update_irq();
          }) {}
    ComUart(const ComUart &) = delete;
    ComUart &operator=(const ComUart &) = delete;

    std::function<void(bool)> irq;
    std::function<void(uint8_t)> on_tx;
    // TXD is driven at its wire tick, even when the CPU services a timer late.
    std::function<void(int, uint64_t)> on_txd;
    std::function<void(int)> on_dtr, on_rts;

    bool irq_pending() const { return (interrupt_id() & 1) == 0; }

    uint8_t read(int reg) {
        switch (reg) {
        case 0: {
            if (lcr_ & 0x80) return dll_;
            if (rx_.empty()) return 0;
            const uint8_t b = rx_.front().data;
            rx_.pop_front();
            arm_timeout();
            update_irq();
            return b;
        }
        case 1: return (lcr_ & 0x80) ? dlm_ : ier_;
        case 2: {
            const uint8_t id = interrupt_id();
            if (id == 2) { thre_irq_ = false; update_irq(); }
            return id | ((fcr_ & 1) ? 0xc0 : 0);
        }
        case 3: return lcr_;
        case 4: return mcr_;
        case 5: {
            const uint8_t v = line_status();
            overrun_ = false;
            if (!rx_.empty()) rx_.front().errors = 0;
            update_irq();
            return v;
        }
        case 6: {
            const uint8_t v = msr_;
            msr_ &= 0xf0;
            update_irq();
            return v;
        }
        case 7: return scr_;
        default: return 0;
        }
    }

    void write(int reg, uint8_t v) {
        switch (reg) {
        case 0:
            if (lcr_ & 0x80) {
                dll_ = v;
                if (!tx_busy_) start_tx(false);
                break;
            }
            if (tx_.size() >= capacity()) break;
            tx_.push_back(v);
            thre_irq_ = false;
            if (!tx_busy_) start_tx(false);
            update_irq();
            break;
        case 1:
            if (lcr_ & 0x80) {
                dlm_ = v;
                if (!tx_busy_) start_tx(false);
                break;
            }
            if (!(ier_ & 2) && (v & 2) && tx_.empty()) thre_irq_ = true;
            ier_ = v & 0x0f;
            update_irq();
            break;
        case 2: {
            const bool changed = (fcr_ ^ v) & 1;
            fcr_ = v & 0xc9;
            if (changed || (v & 2)) { rx_.clear(); overrun_ = false; }
            if (changed || (v & 4)) { tx_.clear(); thre_irq_ = true; }
            arm_timeout();
            update_irq();
            break;
        }
        case 3: lcr_ = v; break;
        case 4: {
            const uint8_t changed = mcr_ ^ v;
            mcr_ = v & 0x1f;
            if ((changed & 1) && on_dtr) on_dtr(!(mcr_ & 1));
            if ((changed & 2) && on_rts) on_rts(!(mcr_ & 2));
            break;
        }
        case 7: scr_ = v; break;
        default: break;
        }
    }

    void write_cts(int state) { modem(0x10, 0x01, state); }
    void write_dsr(int state) { modem(0x20, 0x02, state); }
    void write_rxd(int state) { write_rxd_at(state, now()); }
    // The cable supplies the original wire tick, not the late CPU poll tick.
    void write_rxd_at(int state, uint64_t tick) {
        const bool old = rxd_;
        rxd_ = state != 0;
        if (old && !rxd_ && !rx_busy_ && divisor()) {
            rx_busy_ = true;
            rx_lcr_ = lcr_;
            rx_divisor_ = divisor();
            rx_pos_ = rx_data_ = rx_errors_ = 0;
            rx_timer_.at_ordered(tick + half_ticks(rx_divisor_, 1));
        }
    }

private:
    struct Received { uint8_t data, errors; };

    const uint32_t clock_;
    Timer tx_timer_, rx_timer_, timeout_timer_;
    uint8_t ier_ = 0, lcr_ = 0, mcr_ = 0, scr_ = 0, dll_ = 0, dlm_ = 0, fcr_ = 0, msr_ = 0;
    std::deque<uint8_t> tx_;
    std::deque<Received> rx_;
    bool thre_irq_ = false, overrun_ = false, rx_timeout_ = false;
    bool tx_busy_ = false, rx_busy_ = false, rxd_ = true;
    unsigned tx_divisor_ = 0, rx_divisor_ = 0;
    unsigned tx_pos_ = 0, tx_bits_ = 0, tx_stop_ = 0, rx_pos_ = 0;
    uint16_t tx_frame_ = 0;
    uint8_t tx_data_ = 0, rx_lcr_ = 0, rx_data_ = 0, rx_errors_ = 0;

    unsigned divisor() const { return (unsigned(dlm_) << 8) | dll_; }
    unsigned capacity() const { return (fcr_ & 1) ? 16 : 1; }
    unsigned trigger() const {
        static constexpr unsigned levels[] = {1, 4, 8, 14};
        return (fcr_ & 1) ? levels[fcr_ >> 6] : 1;
    }
    static unsigned data_bits(uint8_t mode) { return 5 + (mode & 3); }
    static unsigned stop_half_bits(uint8_t mode) {
        return (mode & 4) ? (data_bits(mode) == 5 ? 3 : 4) : 2;
    }
    static unsigned data_mask(uint8_t mode) { return (1u << data_bits(mode)) - 1; }
    static bool parity_bit(uint8_t data, uint8_t mode) {
        if (mode & 0x20) return !(mode & 0x10);
        const bool odd = (std::popcount(unsigned(data) & data_mask(mode)) & 1) != 0;
        return (mode & 0x10) ? odd : !odd;
    }
    uint64_t half_ticks(unsigned div, unsigned half) const {
        return (CPU_HZ * 8 * div * half + clock_ / 2) / clock_;
    }
    unsigned frame_half_bits(uint8_t mode) const {
        return 2 * (1 + data_bits(mode) + ((mode & 8) != 0)) + stop_half_bits(mode);
    }
    uint8_t line_status() const {
        uint8_t v = (rx_.empty() ? 0 : (1 | rx_.front().errors)) | (overrun_ ? 2 : 0);
        if (tx_.empty()) v |= tx_busy_ ? 0x20 : 0x60;
        if ((fcr_ & 1) && std::any_of(rx_.begin(), rx_.end(), [](const Received &r) { return r.errors != 0; }))
            v |= 0x80;
        return v;
    }
    uint8_t interrupt_id() const {
        if ((ier_ & 4) && (line_status() & 0x1e)) return 6;
        if (ier_ & 1) {
            if (rx_.size() >= trigger()) return 4;
            if (rx_timeout_ && !rx_.empty()) return 0x0c;
        }
        if ((ier_ & 2) && thre_irq_) return 2;
        if ((ier_ & 8) && (msr_ & 0x0f)) return 0;
        return 1;
    }
    void update_irq() { if (irq) irq(irq_pending()); }

    void modem(uint8_t bit, uint8_t delta, int state) {
        const bool on = state == 0;
        if (((msr_ & bit) != 0) == on) return;
        if (on) msr_ |= bit;
        else msr_ &= ~bit;
        msr_ |= delta;
        update_irq();
    }
    void start_tx(bool chained) {
        if (tx_.empty() || !divisor()) return;
        tx_data_ = tx_.front() & data_mask(lcr_);
        tx_.pop_front();
        tx_busy_ = true;
        thre_irq_ = tx_.empty();
        tx_divisor_ = divisor();
        tx_stop_ = stop_half_bits(lcr_);
        tx_bits_ = 1 + data_bits(lcr_);
        tx_frame_ = uint16_t(tx_data_) << 1;   // start bit, least significant bit first
        if (lcr_ & 8) {
            if (parity_bit(tx_data_, lcr_)) tx_frame_ |= uint16_t(1) << tx_bits_;
            tx_bits_++;
        }
        tx_pos_ = 0;
        const uint64_t tick = chained ? tx_timer_.fired_at() : now();
        if (on_txd) on_txd(0, tick);
        tx_timer_.at_ordered(tick + half_ticks(tx_divisor_, 2));
        update_irq();
    }
    void tx_step() {
        const uint64_t tick = tx_timer_.fired_at();
        ++tx_pos_;
        if (tx_pos_ < tx_bits_) {
            if (on_txd) on_txd((tx_frame_ >> tx_pos_) & 1, tick);
            tx_timer_.at_ordered(tick + half_ticks(tx_divisor_, 2 * (tx_pos_ + 1)) -
                                 half_ticks(tx_divisor_, 2 * tx_pos_));
        } else if (tx_pos_ == tx_bits_) {
            if (on_txd) on_txd(1, tick);
            tx_timer_.at_ordered(tick + half_ticks(tx_divisor_, 2 * tx_bits_ + tx_stop_) -
                                 half_ticks(tx_divisor_, 2 * tx_bits_));
        } else {
            tx_busy_ = false;
            if (on_tx) on_tx(tx_data_);
            start_tx(true);
            update_irq();
        }
    }
    void rx_sample() {
        if (rx_pos_ == 0) {
            if (rxd_) { rx_busy_ = false; return; }  // reject a false start
        } else if (rx_pos_ <= data_bits(rx_lcr_)) {
            if (rxd_) rx_data_ |= uint8_t(1u << (rx_pos_ - 1));
        } else if ((rx_lcr_ & 8) && rx_pos_ == data_bits(rx_lcr_) + 1) {
            if (rxd_ != parity_bit(rx_data_, rx_lcr_)) rx_errors_ |= 4;
        } else {
            if (!rxd_) rx_errors_ |= 8;
            rx_busy_ = false;
            receive(rx_data_, rx_errors_);
            return;
        }
        const unsigned half = 1 + 2 * rx_pos_++;
        rx_timer_.at_ordered(rx_timer_.fired_at() + half_ticks(rx_divisor_, half + 2) - half_ticks(rx_divisor_, half));
    }
    void receive(uint8_t data, uint8_t errors) {
        if (rx_.size() >= capacity()) {
            overrun_ = true;
            if (fcr_ & 1) { update_irq(); return; }
            rx_.clear();
        }
        rx_.push_back({data, errors});
        arm_timeout();
        update_irq();
    }
    void arm_timeout() {
        rx_timeout_ = false;
        timeout_timer_.cancel();
        if ((fcr_ & 1) && !rx_.empty() && divisor())
            timeout_timer_.in(half_ticks(divisor(), 4 * frame_half_bits(lcr_)));
    }
};

}  // namespace hk::fb
