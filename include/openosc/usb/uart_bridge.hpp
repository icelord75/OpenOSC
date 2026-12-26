#pragma once
#include "openosc/bridge_rate.hpp"
#ifdef OPENOSC_BRIDGE_UI_DIAG
#include "openosc/ui/bridge_timing.hpp"
#endif
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
#include "openosc/generator/bridge_irq.hpp"
#endif
#include "openosc/acquisition/uart_rx.hpp"
#include <cstdint>
#include <cstring>
#include "openosc/generator/uart_once.hpp"
#ifdef OPENOSC_BRIDGE_CHAIN
#include "openosc/generator/bridge_tx.hpp"
#endif

namespace openosc::usb {
// One foreground owner. USB interrupts only invalidate the pipe; they never touch Bank 1.
// The producer of RX is serviceRolling(), not the ADC ISR.
class UartBridge {
public:
    static constexpr unsigned TxBytes = 4096;
    static constexpr unsigned MonitorBytes = 8192;
    static constexpr unsigned TxOffset = UartRx::Capacity + MonitorBytes;
    static bool supported(const uint8_t *line, unsigned size) {
        // Manual mode: a PC rate mismatch is advisory. Do not flush queues on baud-only changes.
        return BridgeRate::hostRate(line, size) != 0;
    }
#ifdef OPENOSC_BRIDGE_DIAG
    struct Statistics {
        unsigned received, peak, framing, overflow, lost, fault, queued, flushed, rxMax;
        unsigned completed, pending, flight, dropped, uncertain, txMax;
        unsigned renders, maxCycles, updates;
        unsigned samples, restartMax, longRestarts, missed, idleStarts;
#ifdef OPENOSC_BRIDGE_CHAIN
        unsigned chained, irqMax, starved, txError;
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
        generator::IrqReport irq{};
#endif
#endif
        bool ready, frozen, backlog;
    } stats{};
#endif
    bool bind(UartRx &rx, uint8_t *bank, unsigned bytes) {
        if (rx_ || !bank || rx.fifo != bank || bytes < TxOffset + TxBytes) return false;
        rx_ = &rx;
        bank_ = bank;
#ifdef OPENOSC_BRIDGE_CHAIN
        chain_ = {};
#endif
#ifdef OPENOSC_BRIDGE_DIAG
        stats = {};
#ifdef OPENOSC_BRIDGE_CHAIN
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
        generator::irqProbe.begin();
#endif
#endif
#endif
#ifdef OPENOSC_BRIDGE_UI_DIAG
        ui::bridgeTiming.begin();
#endif
        clearHistory();
        dropped_ = completed_ = uncertain_ = 0;
        clear();
        return true;
    }
    bool valid() const { return rx_ && rx_->fifo == bank_; }
    void revoke(bool captureFault = false) {
#ifdef OPENOSC_BRIDGE_DIAG
        if (rx_) { // First revoke only. Neither FIFO nor display owns this snapshot.
#ifdef OPENOSC_BRIDGE_CHAIN
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
            {
                CriticalSection guard;
                drainChain();
                generator::irqProbe.stop(stats.irq);
            }
#else
            drainChain();
#endif
#endif
            stats.received = rx_->received;
            stats.peak = rx_->peak;
            stats.framing = rx_->framing;
            stats.overflow = rx_->overflow;
            stats.lost = rx_->lostSamples;
            stats.fault = rx_->fault | captureFault;
            stats.queued = rx_->queued;
            stats.completed = completed_;
            stats.pending = count_;
            stats.flight = flight_;
            stats.dropped = dropped_ + count_;
            stats.uncertain = uncertain_ + flight_;
            stats.ready = true;
        }
#else
        (void)captureFault;
#ifdef OPENOSC_BRIDGE_CHAIN
        if (rx_) {
            drainChain();
#ifdef OPENOSC_BRIDGE_UI_DIAG
            auto &m = ui::bridgeTiming;
            m.dma = rx_->peak;
            m.received = rx_->received;
            m.completed = completed_;
            m.framing = rx_->framing;
            m.overflow = rx_->overflow;
            m.lost = rx_->lostSamples;
            m.fault |= rx_->fault | captureFault;
            m.dropped = dropped_ + count_;
            m.uncertain = uncertain_ + flight_;
            m.stop();
#endif
        }
#endif
#endif
        // The bank may already have been returned. Never clear its contents.
        abandonTx();
        rx_ = nullptr;
        bank_ = nullptr;
        zlp_ = false;
    }
    void clear() {
#ifdef OPENOSC_BRIDGE_CHAIN
        if (rx_) drainChain();
#endif
        abandonTx();
        head_ = 0;
        zlp_ = false;
#ifdef OPENOSC_BRIDGE_DIAG
        stats.backlog = false;
        if (valid()) stats.flushed += rx_->queued;
#endif
        if (valid()) rx_->head = rx_->queued = 0;
    }
    // Two Bank 1 rings, independent of the transport queues. No view owns a FIFO cursor.
    static constexpr unsigned History = 128;
    void clearHistory() { tails_[0] = tails_[1] = lengths_[0] = lengths_[1] = 0; }
    unsigned history(bool tx, uint8_t (&out)[History]) const {
        if (!valid()) return 0;
        const auto *base = bank_ + UartRx::Capacity + tx * History;
        const unsigned start = (tails_[tx] + History - lengths_[tx]) % History;
        const unsigned first = lengths_[tx] < History - start ? lengths_[tx] : History - start;
        std::memcpy(out, base + start, first);
        std::memcpy(out + first, base, lengths_[tx] - first);
        return lengths_[tx];
    }
    bool idle() const {
        if (!valid() || count_ || flight_ || zlp_ || rx_->queued || rx_->fault || !rx_->quiet())
            return false;
#ifdef OPENOSC_BRIDGE_CHAIN
        if (chain_.active || chain_.ready || chain_.orphan || chain_.fault || chain_.done) return false;
#endif
        return true;
    }
    unsigned pending() const { return count_; }
    unsigned dropped() const { return dropped_; }
#if defined(OPENOSC_BRIDGE_TMC) && defined(OPENOSC_BRIDGE_CHAIN)
    unsigned chainMax() const { return chain_.chainMax; }
#endif
    unsigned completed() const { return completed_; }
    unsigned uncertain() const { return uncertain_; }
    unsigned inFlight() const { return flight_; }

#ifdef OPENOSC_BRIDGE_CHAIN
    // Retain submitted bytes at the FIFO head until TC. Neither the IRQ nor
    // an early revoke needs to dereference a returned capture bank.
    template<class Driver, class Launch>
    bool pumpChain(Driver &driver, Launch launch, bool rendering) {
        if (!valid() || !driver.bridgeReady()) return false;
        auto &t = chain_;
        unsigned done, slot;
        {
            CriticalSection lock;
            if (t.fault) return false;
            if (t.orphan || t.ready) return true;
            done = t.done;
            t.done = 0;
            slot = t.active ? 1u - t.slot : 0;
        }
        if (done > flight_ || flight_ > count_) return false;
        if (done) {
            const auto *fifo = bank_ + TxOffset;
            const unsigned first = done < TxBytes - head_ ? done : TxBytes - head_;
            remember(true, fifo + head_, first);
            if (done > first) remember(true, fifo, done - first);
            completed_ += done;
            flight_ -= done;
            commit(done);
        }
        const unsigned available = count_ - flight_;
        if (!available) return true;
        uint8_t bytes[generator::BridgeTx::Block];
        t.frame = rx_->frame;
        const unsigned limit = t.frame.block();
        const unsigned n = available < limit ? available : limit;
        for (unsigned i=0; i<n; ++i) bytes[i] = bank_[TxOffset + (head_ + flight_ + i) % TxBytes];
        t.offer = n;
        t.offerSlot = slot;
#ifdef OPENOSC_BRIDGE_DIAG
        t.offerIdle = rendering;
#endif
#if defined(OPENOSC_BRIDGE_DIAG) || defined(OPENOSC_BRIDGE_UI_DIAG)
        t.offerBacklog = available > n;
#endif
        if (!driver.prepareChain(t, slot, bytes, n) || !launch(driver)) return false;
        flight_ += n;
        return true;
    }
#endif
    // Only the foreground USB poll starts TX. Encode with interrupts enabled.
    // The caller checks the CDC generation again while enabling the one-shot.
    template<class Driver, class Launch> bool pump(Driver &driver, Launch launch) {
        if (!valid() || !driver.bridgeReady()) return false;
        if (driver.busy()) return true;
        if (flight_) remember(true, bank_ + Staged, flight_);
        completed_ += flight_;
        flight_ = 0;
        if (!count_) return true;
        uint8_t bytes[generator::UartBurstBytes];
        const unsigned n = peek(bytes, sizeof bytes);
        if (!driver.prepareBridge(bytes, n)) return false;
        if (!launch(driver)) return false;
#ifdef OPENOSC_BRIDGE_DIAG
        // Only consecutive launches with guaranteed queued work throughout.
        if (stats.backlog) {
            uint32_t end, next;
            if (driver.restartTimes(end, next)) {
                const uint32_t cycles = next - end;
                ++stats.samples;
                if (cycles > stats.restartMax) stats.restartMax = cycles;
                if (cycles > 7000U * 200U) ++stats.longRestarts;
            } else ++stats.missed;
        }
        stats.backlog = count_ > n;
#endif
        std::memcpy(bank_ + Staged, bytes, n);
        flight_ = n;
        return commit(n);
    }
    bool put(uint8_t byte) {
        if (!valid() || count_ == TxBytes) return false;
        bank_[TxOffset + (head_ + count_) % TxBytes] = byte & rx_->frame.mask();
        ++count_;
#ifdef OPENOSC_BRIDGE_DIAG
        if (count_ > stats.txMax) stats.txMax = count_;
#endif
        return true;
    }
    // The TX driver commits only after accepting the burst.
    unsigned peek(uint8_t *out, unsigned limit) const {
        if (!valid()) return 0;
        const unsigned n = count_ < limit ? count_ : limit;
        for (unsigned i = 0; i < n; ++i) out[i] = bank_[TxOffset + (head_ + i) % TxBytes];
        return n;
    }
    bool commit(unsigned n) {
        if (!valid() || n > count_) return false;
        head_ = (head_ + n) % TxBytes;
        count_ -= n;
        return true;
    }
    // Stage into the USB-owned buffer. transmit checks generation and clearMask atomically.
    template<class Submit> bool send(uint8_t *out, unsigned limit, Submit submit) {
        if (!valid() || !limit) return false;
        const unsigned n = rx_->queued < limit ? rx_->queued : limit;
        if (!n && !zlp_) return false;
        for (unsigned i = 0; i < n; ++i) out[i] = bank_[(rx_->head + i) % UartRx::Capacity];
        if (!submit(n)) return false;
        if (n) remember(false, out, n);
        rx_->head += n;
        rx_->queued -= n;
        zlp_ = n && !(n % 64);
        return true;
    }
private:
    static constexpr unsigned Staged = UartRx::Capacity + 2 * History;
    static_assert(Staged + generator::UartBurstBytes <= TxOffset);
    static_assert(History <= 255);
    uint8_t lengths_[2]{}, tails_[2]{};
    void remember(bool tx, const uint8_t *bytes, unsigned n) {
        auto *dst = bank_ + UartRx::Capacity + tx * History;
        const unsigned add = n < History ? n : History;
        const unsigned tail = tails_[tx];
        const unsigned first = add < History - tail ? add : History - tail;
        bytes += n - add;
        std::memcpy(dst + tail, bytes, first);
        if (first < add) std::memcpy(dst, bytes + first, add - first);
        tails_[tx] = (tail + add) % History;
        const unsigned size = lengths_[tx] + add;
        lengths_[tx] = size < History ? size : History;
    }
#ifdef OPENOSC_BRIDGE_CHAIN
    generator::BridgeTx chain_{};
    void drainChain() {
        auto &t = chain_;
        if (!t.offer) return;
        CriticalSection lock;
        t.cancel();
#ifdef OPENOSC_BRIDGE_UI_DIAG
        ui::bridgeTiming.noReady = t.starved;
        ui::bridgeTiming.fault |= t.fault;
#endif
        const unsigned done = t.done;
        t.done = 0;
        if (flight_ && done <= flight_ && flight_ <= count_) {
            completed_ += done;
            count_ -= done;
            flight_ -= done;
            // READY was reserved in count_ but never reached the pin.
            if (flight_ > t.active) flight_ = t.active;
            count_ -= flight_;
        }
#ifdef OPENOSC_BRIDGE_DIAG
        stats.samples = t.samples;
        stats.restartMax = t.restartMax;
        stats.longRestarts = t.longRestarts;
        stats.chained = t.chained;
        stats.idleStarts = t.idleStarts;
        stats.irqMax = t.irqMax;
        stats.starved = t.starved;
        stats.txError = t.fault;
#endif
    }
#endif
    void abandonTx() {
        dropped_ += count_;
        uncertain_ += flight_; // May have reached the pin. Never enqueue it again.
        count_ = flight_ = 0;
    }
    unsigned completed_ = 0, uncertain_ = 0, flight_ = 0;
    UartRx *rx_ = nullptr;
    uint8_t *bank_ = nullptr;
    unsigned count_ = 0, head_ = 0, dropped_ = 0;
    bool zlp_ = false;
};
}
