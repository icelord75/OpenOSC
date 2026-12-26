#include "openosc/usb/bridge_session.hpp"
#include "openosc/scpi/parser.hpp"
#include <unity.h>
#include "openosc/ui/bridge_lines.hpp"
#include "openosc/instrument/mode_policy.hpp"
#include <cstring>
#include <initializer_list>

using namespace openosc;
using usb::UartBridge;
static uint8_t bank[131072];
static UartRx rx;
static UartBridge bridge;
void setUp() {
    memset(bank, 0xa5, sizeof bank);
    rx.begin(bank);
    TEST_ASSERT_TRUE(bridge.bind(rx, bank, sizeof bank));
}
void tearDown() { bridge.revoke(); rx.end(false); }

// Empty the software RX queue immediately, as if CDC took each byte at
// the stop sample. Even in this worst case no back-to-back frame is idle.
void continuous_frames() {
    for (unsigned rate : {300u, 12345u, 115200u}) {
        rx.begin(bank,rate);
        for (unsigned i=0;i<40000;++i) rx.sample(true);
        TEST_ASSERT_TRUE(bridge.idle());
        constexpr unsigned frames=240;
        unsigned read=0;
        for (uint64_t i=0; i*rate < frames*10000000ull; ++i) {
            unsigned bit = unsigned(i*rate/1000000);
            unsigned frame=bit/10, pos=bit%10;
            const uint8_t value=frame%3==0 ? 0xff : frame%3==1 ? 0 : (frame|128);
            rx.sample(pos==9 || (pos && (value & (1u<<(pos-1)))));
            if (rx.queued) {
                uint8_t b;
                TEST_ASSERT_EQUAL_UINT(1,rx.read(&b,1));
                TEST_ASSERT_EQUAL_UINT8(value,b);
                ++read;
            }
            TEST_ASSERT_FALSE(bridge.idle());
        }
        TEST_ASSERT_EQUAL_UINT(frames,read);
        TEST_ASSERT_EQUAL_UINT(0,rx.framing);
        for (unsigned i=0;i<(1000000+rate-1)/rate+2;++i) rx.sample(true);
        TEST_ASSERT_TRUE(bridge.idle());
    }
}

void stop_guard() {
    for (unsigned rate : {300u, 600u, 9600u, 12345u, 74880u, 115200u}) {
        rx.begin(bank,rate);
        const unsigned sync=(10000000+rate-1)/rate;
        for (unsigned i=1;i<sync;++i) rx.sample(true);
        TEST_ASSERT_FALSE(bridge.idle());
        rx.sample(true);
        TEST_ASSERT_TRUE(bridge.idle());
        rx.sample(false);
        for (unsigned i=1;i<=sync && !rx.received;++i) rx.sample(i*rate>=1000000);
        uint8_t b;
        TEST_ASSERT_EQUAL_UINT(1,rx.read(&b,1));
        TEST_ASSERT_EQUAL_UINT8(0xff,b);
        const unsigned guard=(1500000+rate-1)/rate;
        for (unsigned i=1;i<guard;++i) rx.sample(true);
        TEST_ASSERT_FALSE(bridge.idle());
        rx.sample(true);
        TEST_ASSERT_TRUE(bridge.idle());
        rx.gap(1);
        for (unsigned i=1;i<sync;++i) rx.sample(true);
        TEST_ASSERT_FALSE(bridge.idle());
        for (unsigned i=0;i<70000;++i) rx.sample(true);
        TEST_ASSERT_TRUE(bridge.idle());
        rx.sample(false);
        TEST_ASSERT_FALSE(bridge.idle());
    }
}

void idle_gate() {
    TEST_ASSERT_FALSE(bridge.idle());
    for (unsigned i=0;i<100;++i) rx.sample(true);
    TEST_ASSERT_TRUE(bridge.idle());
    rx.center=500000;
    TEST_ASSERT_FALSE(bridge.idle());
    rx.center=0;
    rx.queued=64;
    TEST_ASSERT_FALSE(bridge.idle());
    uint8_t out[64];
    TEST_ASSERT_TRUE(bridge.send(out,64,[](unsigned){return true;}));
    TEST_ASSERT_FALSE(bridge.idle()); // ZLP owed
    TEST_ASSERT_TRUE(bridge.send(out,64,[](unsigned){return true;}));
    TEST_ASSERT_TRUE(bridge.idle());
    TEST_ASSERT_TRUE(bridge.put(42));
    TEST_ASSERT_FALSE(bridge.idle());
    TEST_ASSERT_EQUAL(1,bridge.pending());
}
void format() {
    const uint32_t rate = 115200;
    uint8_t line[] = {uint8_t(rate), uint8_t(rate>>8), uint8_t(rate>>16), 0, 0, 0, 8};
    TEST_ASSERT_FALSE(UartBridge::supported(nullptr, 7));
    TEST_ASSERT_TRUE(UartBridge::supported(line, 7));
    TEST_ASSERT_EQUAL(115200,BridgeRate::hostRate(line,7));
    line[0]=44; line[1]=1; line[2]=0;
    TEST_ASSERT_EQUAL(300,BridgeRate::hostRate(line,7));
    TEST_ASSERT_TRUE(UartBridge::supported(line,7));
    line[0]=line[1]=0;
    TEST_ASSERT_FALSE(UartBridge::supported(line,7));
    line[0]=1;
    for (unsigned i = 4; i < 7; ++i) {
        line[i] ^= (i==5 ? 3 : 1);
        TEST_ASSERT_FALSE(UartBridge::supported(line, 7));
        line[i] ^= (i==5 ? 3 : 1);
    }
    TEST_ASSERT_FALSE(UartBridge::supported(line, 6));
    TEST_ASSERT_FALSE(UartBridge::supported(line, 64));
}
void ownership() {
    TEST_ASSERT_FALSE(bridge.bind(rx, bank, sizeof bank));
    bridge.revoke();
    TEST_ASSERT_FALSE(bridge.bind(rx, bank + 1, sizeof bank - 1));
    TEST_ASSERT_FALSE(bridge.bind(rx, bank, UartBridge::TxOffset + UartBridge::TxBytes - 1));
    TEST_ASSERT_TRUE(bridge.bind(rx, bank, sizeof bank));
    rx.end(true);
    TEST_ASSERT_FALSE(bridge.put(0));
    TEST_ASSERT_FALSE(bridge.commit(0));
    TEST_ASSERT_EQUAL_UINT(0, bridge.peek(bank, 1));
    TEST_ASSERT_FALSE(bridge.send(bank, 1, [](unsigned) { return true; }));
}
void literal_commands_and_session_reset() {
    const char bytes[] = "*IDN?\nOUTP ON\r\n\0\x11\x13\xff";
    uint8_t out[sizeof bytes];
    for (char b : bytes) TEST_ASSERT_TRUE(bridge.put(uint8_t(b)));
    TEST_ASSERT_EQUAL_UINT(sizeof bytes, bridge.peek(out, sizeof out));
    TEST_ASSERT_EQUAL_MEMORY(bytes, out, sizeof bytes);
    rx.queued = 12;
    bridge.clear();
    TEST_ASSERT_EQUAL_UINT(0, bridge.pending());
    TEST_ASSERT_EQUAL_UINT(sizeof bytes, bridge.dropped());
    TEST_ASSERT_EQUAL_UINT(0, rx.queued);
    TEST_ASSERT_FALSE(bridge.commit(1));
}
void backpressure() {
    for (unsigned i=0;i<100;++i) rx.sample(true);
    TEST_ASSERT_TRUE(bridge.idle());
    unsigned sent = 0, next = 0;
    for (unsigned pass = 0; pass < 1100; ++pass) {
        while (bridge.put(uint8_t(next))) ++next;
        TEST_ASSERT_EQUAL_UINT(UartBridge::TxBytes, next - sent);
        TEST_ASSERT_FALSE(bridge.idle());
        uint8_t block[63];
        TEST_ASSERT_EQUAL_UINT(63, bridge.peek(block, sizeof block));
        for (auto byte : block) TEST_ASSERT_EQUAL_UINT8(sent++, byte);
        TEST_ASSERT_TRUE(bridge.commit(63));
    }
    TEST_ASSERT_FALSE(bridge.idle());
    TEST_ASSERT_TRUE(bridge.commit(bridge.pending()));
    TEST_ASSERT_TRUE(bridge.idle());
    TEST_ASSERT_EQUAL_UINT8(0xa5, bank[UartBridge::TxOffset - 1]);
    TEST_ASSERT_EQUAL_UINT8(0xa5, bank[UartBridge::TxOffset + UartBridge::TxBytes]);
}
void wrapped_input_and_short_packet() {
    uint8_t out[512];
    rx.head = 65530;
    rx.queued = 512;
    for (unsigned i = 0; i < rx.queued; ++i) bank[(rx.head + i) % 65536] = uint8_t(i);
    TEST_ASSERT_FALSE(bridge.send(out, sizeof out, [](unsigned) { return false; }));
    TEST_ASSERT_EQUAL_UINT(512, rx.queued);
    TEST_ASSERT_TRUE(bridge.send(out, sizeof out, [](unsigned n) { return n == 512; }));
    for (unsigned i = 0; i < 512; ++i) TEST_ASSERT_EQUAL_UINT8(i, out[i]);
    TEST_ASSERT_FALSE(bridge.send(out, sizeof out, [](unsigned) { return false; }));
    TEST_ASSERT_TRUE(bridge.send(out, sizeof out, [](unsigned n) { return !n; }));
    TEST_ASSERT_FALSE(bridge.send(out, sizeof out, [](unsigned) { return true; }));
    rx.queued = 64;
    TEST_ASSERT_TRUE(bridge.send(out, sizeof out, [](unsigned n) { return n == 64; }));
    bridge.clear();
    TEST_ASSERT_FALSE(bridge.send(out, sizeof out, [](unsigned) { return true; }));
}
void unfinished_scpi() {
    scpi::Parser parser;
    TEST_ASSERT_FALSE(parser.hasInput());
    TEST_ASSERT_TRUE(parser.feed('*'));
    TEST_ASSERT_TRUE(parser.hasInput());
    TEST_ASSERT_TRUE(parser.feed('\n'));
    TEST_ASSERT_TRUE(parser.hasInput());
    parser.reset();
    TEST_ASSERT_FALSE(parser.hasInput());
}
struct FakeCapture {
    bool owned = false, failStart = false, failStop = false, lost = false;
    bool bridgeOwned() const { return owned; }
    bool beginBridge() {
        owned = !failStart || failStop;
        return !failStart;
    }
    bool endBridge() {
        bridge.revoke();
        owned = failStop;
        return !owned;
    }
    UartBridge *bridgeStream() { return lost ? nullptr : &bridge; }
};
void lifecycle() {
    FakeCapture hw;
    usb::BridgeSession<FakeCapture> session;
    hw.owned = true;
    TEST_ASSERT_FALSE(session.enter(hw));
    TEST_ASSERT_FALSE(session.selected());
    hw.owned = false;
    hw.failStart = true;
    TEST_ASSERT_FALSE(session.enter(hw));
    TEST_ASSERT_FALSE(session.selected());
    hw.failStart = false;
    TEST_ASSERT_TRUE(session.enter(hw));
    TEST_ASSERT_FALSE(session.enter(hw));
    TEST_ASSERT_NULL(session.stream());
    TEST_ASSERT_FALSE(session.mustStop(false, false, true));
    TEST_ASSERT_FALSE(session.mustStop(true, true, false));
    TEST_ASSERT_EQUAL_PTR(&bridge, session.stream());
    TEST_ASSERT_TRUE(session.stream()->put('*'));
    session.clear();
    TEST_ASSERT_EQUAL_UINT(0, bridge.pending());
    TEST_ASSERT_TRUE(session.mustStop(true, false, true));
    hw.failStop = true;
    session.detach();
    TEST_ASSERT_TRUE(session.selected());
    TEST_ASSERT_TRUE(session.blocked());
    TEST_ASSERT_TRUE(hw.owned);
    TEST_ASSERT_NULL(session.stream());
    TEST_ASSERT_FALSE(session.leave());
    TEST_ASSERT_TRUE(session.mustStop(false, false, true));
    hw.failStop = false;
    session.detach();
    TEST_ASSERT_FALSE(hw.owned);
    TEST_ASSERT_TRUE(session.selected());
    TEST_ASSERT_TRUE(session.blocked());
    TEST_ASSERT_FALSE(session.enter(hw));
    TEST_ASSERT_TRUE(session.leave());
    TEST_ASSERT_FALSE(session.selected());
}
void rollback_and_fault() {
    FakeCapture hw;
    usb::BridgeSession<FakeCapture> session;
    hw.failStart = hw.failStop = true;
    TEST_ASSERT_FALSE(session.enter(hw));
    TEST_ASSERT_TRUE(session.blocked());
    TEST_ASSERT_FALSE(session.leave());
    hw.failStart = hw.failStop = false;
    session.detach();
    TEST_ASSERT_TRUE(session.leave());
    TEST_ASSERT_TRUE(bridge.bind(rx, bank, sizeof bank));
    TEST_ASSERT_TRUE(session.enter(hw));
    TEST_ASSERT_FALSE(session.mustStop(true, true, false));
    TEST_ASSERT_TRUE(session.mustStop(false, true, false));
    hw.lost = true;
    TEST_ASSERT_NULL(session.stream());
    TEST_ASSERT_TRUE(session.mustStop(true, true, false));
    session.detach();
    TEST_ASSERT_TRUE(session.blocked());
}
struct TxDriver {
    bool sending = false, healthy = true;
#ifdef OPENOSC_BRIDGE_DIAG
    bool recorded = true;
    uint32_t tc = 0xfffffff0u, start = 0;
    bool restartTimes(uint32_t &end, uint32_t &next) const {
        end = tc;
        next = start;
        return recorded;
    }
#endif
    unsigned launches = 0, n = 0;
    uint8_t bytes[64]{};
    bool busy() const { return sending; }
    bool bridgeReady() const { return healthy; }
    bool prepareBridge(const uint8_t *data, unsigned count) {
        if (!count || count > sizeof bytes || sending) return false;
        memcpy(bytes, data, count);
        n = count;
        return true;
    }
    bool launchBridge() { ++launches; sending = true; return true; }
};
static bool launch(TxDriver &out) { return out.launchBridge(); }
#ifdef OPENOSC_BRIDGE_DIAG
void render_tx() {
    struct Hardware : FakeCapture {
        TxDriver tx;
        TxDriver &generator() { return tx; }
    } hw;
    usb::BridgeSession<Hardware> session;
    auto start = [](TxDriver &tx, bool &) { return tx.launchBridge(); };
    TEST_ASSERT_TRUE(session.enter(hw));
    for (unsigned i = 0; i < 130; ++i) bridge.put(i);
    TEST_ASSERT_TRUE(session.pump(true, start)); // Waiting for the host.
    TEST_ASSERT_EQUAL_UINT(0, hw.tx.launches);
    TEST_ASSERT_FALSE(session.mustStop(true, true, false));
    TEST_ASSERT_TRUE(session.pump(true, start));
    TEST_ASSERT_EQUAL_UINT(64, hw.tx.n);
    TEST_ASSERT_TRUE(session.pump(true, start)); // Still busy.
    TEST_ASSERT_EQUAL_UINT(66, bridge.pending());
    TEST_ASSERT_EQUAL_UINT(1, bridge.stats.idleStarts);
    hw.tx.sending = false;
    TEST_ASSERT_TRUE(session.pump(false, start));
    TEST_ASSERT_EQUAL_UINT(2, bridge.pending());
    TEST_ASSERT_EQUAL_UINT(1, bridge.stats.idleStarts);
    hw.tx.sending = false;
    TEST_ASSERT_TRUE(session.pump(true, [](TxDriver &, bool &stale) {
        stale = true; // Reset during encoding.
        return false;
    }));
    TEST_ASSERT_FALSE(session.blocked());
    TEST_ASSERT_EQUAL_UINT(2, bridge.pending());
    session.clear();
    bridge.put(77);
    TEST_ASSERT_TRUE(session.pump(true, start));
    TEST_ASSERT_EQUAL_UINT(1, hw.tx.n);
    TEST_ASSERT_EQUAL_UINT(77, hw.tx.bytes[0]);
    TEST_ASSERT_EQUAL_UINT(2, bridge.stats.idleStarts);
    hw.tx.sending = false;
    bridge.put(78);
    TEST_ASSERT_FALSE(session.pump(true, [](TxDriver &, bool &) { return false; }));
    TEST_ASSERT_TRUE(session.blocked());
    TEST_ASSERT_TRUE(hw.owned);
    TEST_ASSERT_TRUE(session.pump(true, start));
    TEST_ASSERT_EQUAL_UINT(3, hw.tx.launches);
    TEST_ASSERT_TRUE(session.mustStop(true, true, false));
    session.detach();
    TEST_ASSERT_FALSE(hw.owned);
}
void restart_intervals() {
    TxDriver d;
    auto burst = [&](unsigned bytes) {
        while (bytes--) TEST_ASSERT_TRUE(bridge.put(1));
        d.sending = false;
        TEST_ASSERT_TRUE(bridge.pump(d, launch));
    };
    burst(65);
    TEST_ASSERT_EQUAL_UINT(0, bridge.stats.samples);
    burst(64);
    TEST_ASSERT_EQUAL_UINT(16, bridge.stats.restartMax);
    d.tc = 0;
    d.start = 1400000;
    burst(64);
    TEST_ASSERT_EQUAL_UINT(0, bridge.stats.longRestarts);
    ++d.start;
    burst(64);
    TEST_ASSERT_EQUAL_UINT(1, bridge.stats.longRestarts);
    TEST_ASSERT_EQUAL_UINT(1400001, bridge.stats.restartMax);
    d.recorded = false;
    burst(0);
    TEST_ASSERT_EQUAL_UINT(1, bridge.stats.missed);
    d.recorded = true;
    burst(65); // Previous block drained the FIFO.
    bridge.clear();
    burst(1);
    TEST_ASSERT_EQUAL_UINT(3, bridge.stats.samples);
}
void diagnostic_snapshot() {
    TxDriver driver;
    bridge.put(42);
    bridge.pump(driver, launch);
    bridge.put(43);
    rx.peak = 59991;
    rx.queued = 23;
    bridge.clear();
    bridge.put(44);
    rx.queued = 7;
    bridge.revoke(true);
    bridge.revoke();
    const auto &s = bridge.stats;
    TEST_ASSERT_TRUE(s.ready && s.fault);
    TEST_ASSERT_EQUAL_UINT(59991, s.peak);
    TEST_ASSERT_EQUAL_UINT(1, s.pending);
    TEST_ASSERT_EQUAL_UINT(2, s.dropped);
    TEST_ASSERT_EQUAL_UINT(1, s.uncertain);
    TEST_ASSERT_EQUAL_UINT(23, s.flushed);
    TEST_ASSERT_EQUAL_UINT(7, s.queued);
    TEST_ASSERT_TRUE(bridge.bind(rx,bank,sizeof bank));
    TEST_ASSERT_FALSE(bridge.stats.ready);
    TEST_ASSERT_EQUAL_UINT(0,bridge.stats.peak);
}
#endif
void monitor_ring() {
    uint8_t out[256], view[UartBridge::History];
    unsigned sent=0;
    rx.head=UartRx::Capacity-17;
    for (unsigned n : {1u,63u,64u,1u,127u,128u,200u,33u}) {
        for (unsigned i=0; i<n; ++i) bank[(rx.head+i)%UartRx::Capacity]=uint8_t(sent+i);
        rx.queued=n;
        TEST_ASSERT_TRUE(bridge.send(out,n,[](unsigned){return true;}));
        sent+=n;
        const unsigned size=sent<128 ? sent : 128;
        TEST_ASSERT_EQUAL_UINT(size,bridge.history(false,view));
        for (unsigned i=0;i<size;++i) TEST_ASSERT_EQUAL_UINT8(uint8_t(sent-size+i),view[i]);
        TEST_ASSERT_EQUAL_UINT(0,bridge.history(true,view));
        TEST_ASSERT_EQUAL_UINT8(0xa5,bank[UartBridge::TxOffset]);
    }
    bridge.clearHistory();
    TEST_ASSERT_EQUAL_UINT(0,bridge.history(false,view));
}
void terminal_lines() {
    uint8_t text[128]{};
    std::memcpy(text,"A\r\nB\rC\n\nD",9);
    ui::BridgeLines mixed(text,9);
    TEST_ASSERT_EQUAL_UINT(5,mixed.count);
    TEST_ASSERT_EQUAL_UINT(3,mixed.line[1].start);
    TEST_ASSERT_EQUAL_UINT(0,mixed.line[3].length);
    TEST_ASSERT_FALSE(mixed.line[4].terminated);
    TEST_ASSERT_EQUAL_UINT(2,mixed.scrollLimit());
    std::memset(text,'\n',128);
    TEST_ASSERT_EQUAL_UINT(125,ui::BridgeLines(text,128).scrollLimit());
    std::memset(text,'x',128);
    TEST_ASSERT_EQUAL_UINT(4,ui::BridgeLines(text,128).count);
    text[32]='\r'; text[33]='\n';
    ui::BridgeLines exact(text,34);
    TEST_ASSERT_EQUAL_UINT(1,exact.count);
    TEST_ASSERT_TRUE(exact.line[0].terminated);
    TEST_ASSERT_EQUAL_UINT(0,ui::BridgeLines(text,0).count);
}
void monitor() {
    uint8_t out[64], view[UartBridge::History];
    for (unsigned i = 0; i < 32; ++i) bank[i] = i;
    rx.queued = 32;
    TEST_ASSERT_FALSE(bridge.send(out, 64, [](unsigned) { return false; }));
    TEST_ASSERT_EQUAL_UINT(0, bridge.history(false, view));
    TEST_ASSERT_TRUE(bridge.send(out, 30, [](unsigned) { return true; }));
    TEST_ASSERT_TRUE(bridge.send(out, 1, [](unsigned) { return true; }));
    TEST_ASSERT_EQUAL_UINT(31, bridge.history(false, view));
    TEST_ASSERT_EQUAL_MEMORY(bank, view, 31);
    TxDriver driver;
    TEST_ASSERT_TRUE(bridge.put(42));
    TEST_ASSERT_TRUE(bridge.pump(driver, launch));
    TEST_ASSERT_EQUAL_UINT(0, bridge.history(true, view));
    driver.sending = false;
    TEST_ASSERT_TRUE(bridge.pump(driver, launch));
    TEST_ASSERT_EQUAL_UINT(1, bridge.history(true, view));
    TEST_ASSERT_EQUAL_UINT8(42, view[0]);
    TEST_ASSERT_TRUE(bridge.put(7));
    bridge.clearHistory();
    TEST_ASSERT_EQUAL_UINT(0, bridge.history(true, view));
    TEST_ASSERT_EQUAL_UINT(0, bridge.history(false, view));
    TEST_ASSERT_EQUAL_UINT(1, rx.queued);
    TEST_ASSERT_EQUAL_UINT(1, bridge.pending());
    TEST_ASSERT_EQUAL_UINT(1, bridge.completed());
}
#if OPENOSC_BOARD == 703
void carousel() {
    using M = MeasurementMode;
    for (auto m : {M::Oscilloscope, M::Multimeter, M::Generator}) {
        TEST_ASSERT_FALSE(opensBridge(m, false));
        TEST_ASSERT_TRUE(tapMode(m, false) == nextMode(m));
        TEST_ASSERT_EQUAL(m == M::Generator, opensBridge(m, true));
    }
    TEST_ASSERT_TRUE(tapMode(M::Oscilloscope, true) == M::Multimeter);
    TEST_ASSERT_TRUE(tapMode(M::Multimeter, true) == M::Generator);
}
#endif
void tx_stream() {
    TxDriver driver;
    unsigned produced = 0, observed = 0;
    constexpr unsigned total = 1024 * 1024;
    while (observed < total) {
        const unsigned packet = 1 + produced % 65;
        for (unsigned i = 0; i < packet && produced < total; ++i)
            if (bridge.put(uint8_t(produced ^ (produced >> 8)))) ++produced;
        TEST_ASSERT_TRUE(bridge.pump(driver, launch));
        TEST_ASSERT_TRUE(driver.sending);
        const auto issued = driver.launches;
        TEST_ASSERT_TRUE(bridge.pump(driver, launch));
        TEST_ASSERT_EQUAL_UINT(issued, driver.launches);
        TEST_ASSERT_EQUAL_UINT(observed, bridge.completed());
        for (unsigned i = 0; i < driver.n; ++i) {
            TEST_ASSERT_EQUAL_UINT8(observed ^ (observed >> 8), driver.bytes[i]);
            ++observed;
        }
        driver.sending = false;
    }
    TEST_ASSERT_TRUE(bridge.pump(driver, launch));
    TEST_ASSERT_FALSE(driver.sending);
    TEST_ASSERT_EQUAL_UINT(total, bridge.completed());
    TEST_ASSERT_EQUAL_UINT(0, bridge.pending() + bridge.uncertain() + bridge.dropped());
}
void tx_reset_and_failure() {
    TxDriver driver;
    for (unsigned i = 0; i < 65; ++i) TEST_ASSERT_TRUE(bridge.put(i));
    TEST_ASSERT_FALSE(bridge.pump(driver, [](TxDriver &) { return false; }));
    TEST_ASSERT_EQUAL_UINT(65, bridge.pending());
    TEST_ASSERT_TRUE(bridge.pump(driver, launch));
    TEST_ASSERT_EQUAL_UINT(64, bridge.inFlight());
    TEST_ASSERT_EQUAL_UINT(1, bridge.pending());
    bridge.clear();
    TEST_ASSERT_EQUAL_UINT(64, bridge.uncertain());
    TEST_ASSERT_EQUAL_UINT(1, bridge.dropped());
    TEST_ASSERT_TRUE(bridge.put(42));
    TEST_ASSERT_TRUE(bridge.pump(driver, launch));
    TEST_ASSERT_EQUAL_UINT(1, driver.launches);
    driver.sending = false;
    TEST_ASSERT_TRUE(bridge.pump(driver, launch));
    TEST_ASSERT_EQUAL_UINT(1, driver.n);
    TEST_ASSERT_EQUAL_UINT8(42, driver.bytes[0]);
    driver.healthy = driver.sending = false;
    TEST_ASSERT_FALSE(bridge.pump(driver, launch));
    bridge.revoke();
    TEST_ASSERT_EQUAL_UINT(65, bridge.uncertain());
    TEST_ASSERT_EQUAL_UINT(0, bridge.completed());
    TEST_ASSERT_EQUAL_UINT(2, driver.launches);
}
void tx_encoding() {
    uint16_t raw[1024], hex[1024];
    uint8_t bytes[65]{};
    TEST_ASSERT_FALSE(generator::uartBytes(bytes, 0, 4095, raw));
    TEST_ASSERT_FALSE(generator::uartBytes(bytes, 65, 4095, raw));
    for (unsigned i = 0; i < 256; ++i) {
        bytes[0] = i;
        char s[3];
        const char *digits = "0123456789abcdef";
        s[0] = digits[i >> 4]; s[1] = digits[i & 15]; s[2] = 0;
        TEST_ASSERT_EQUAL_UINT(18, generator::uartBytes(bytes, 1, 4095, raw));
        TEST_ASSERT_EQUAL_UINT(18, generator::uartOnce(s, 4095, hex));
        TEST_ASSERT_EQUAL_MEMORY(raw, hex, 18 * sizeof raw[0]);
        for (unsigned j = 0; j < 18; ++j) {
            const bool high = j < 4 || j >= 13 || (j > 4 && ((i >> (j - 5)) & 1));
            TEST_ASSERT_EQUAL_UINT16(high ? 4095 : 0, raw[j]);
        }
    }
}
#ifdef OPENOSC_BRIDGE_CHAIN
struct ChainDriver {
    generator::BridgeTx *tx = nullptr;
    bool race = false;
    uint16_t table[1024]{};
    bool bridgeReady() const { return true; }
    bool prepareChain(generator::BridgeTx &pipe, unsigned slot, const uint8_t *data, unsigned n) {
        tx = &pipe;
        if (race) { race = false; pipe.complete(500); }
        pipe.samples[slot] = generator::uartBytes(data,n,4095,table+slot*512,512,pipe.frame);
        return pipe.samples[slot] == 8 + pipe.frame.bits()*n;
    }
    bool launchBridge() {
        if (tx->publish()) tx->started(600, 0, false);
        return !tx->fault;
    }
};
void chain_formats() {
    for (uint8_t id=0;id<12;++id) {
        ChainDriver d;
        rx.frame={id};
        const auto n=rx.frame.block();
        for (unsigned i=0;i<2*n;++i) TEST_ASSERT_TRUE(bridge.put(0xff));
        uint8_t first=0;
        TEST_ASSERT_EQUAL(1,bridge.peek(&first,1));
        TEST_ASSERT_EQUAL(rx.frame.mask(),first);
        for (unsigned i=0;i<2;++i) {
            TEST_ASSERT_TRUE(bridge.pumpChain(d,[](auto &g){return g.launchBridge();},false));
            TEST_ASSERT_EQUAL(8+rx.frame.bits()*n,d.tx->samples[i]);
        }
        TEST_ASSERT_EQUAL(n,d.tx->active);
        TEST_ASSERT_EQUAL(n,d.tx->ready);
        TEST_ASSERT_FALSE(bridge.idle());
        TEST_ASSERT_TRUE(d.tx->complete(100));
        d.tx->started(110,1,true);
        TEST_ASSERT_FALSE(d.tx->complete(200));
        TEST_ASSERT_TRUE(bridge.pumpChain(d,[](auto &g){return g.launchBridge();},false));
        TEST_ASSERT_EQUAL(0,bridge.inFlight());
    }
}
void chain_order() {
    ChainDriver d;
    auto start = [](auto &g) { return g.launchBridge(); };
    for (unsigned i=0; i<145; ++i) bridge.put(i);
    TEST_ASSERT_TRUE(bridge.pumpChain(d, start, true));
    auto &t = *d.tx;
    TEST_ASSERT_EQUAL_UINT(48,t.active);
#ifdef OPENOSC_BRIDGE_DIAG
    TEST_ASSERT_EQUAL_UINT(1,t.idleStarts);
#endif
    TEST_ASSERT_TRUE(bridge.pumpChain(d, start, true));
    TEST_ASSERT_EQUAL_UINT(48,t.ready);
    TEST_ASSERT_EQUAL_UINT(4095,d.table[487]);
    TEST_ASSERT_EQUAL_UINT(0,d.table[488]);
    TEST_ASSERT_EQUAL_UINT(4095,d.table[512+487]);
    TEST_ASSERT_TRUE(bridge.pumpChain(d, start, false));
    TEST_ASSERT_EQUAL_UINT(96,bridge.inFlight());
    TEST_ASSERT_TRUE(t.complete(0xfffffff0u));
    t.started(32,1,true);
#ifdef OPENOSC_BRIDGE_TMC
    TEST_ASSERT_EQUAL_UINT(48,bridge.chainMax());
#endif
#ifdef OPENOSC_BRIDGE_DIAG
    TEST_ASSERT_EQUAL_UINT(48,t.restartMax);
    TEST_ASSERT_EQUAL_UINT(1,t.chained);
#endif
    d.race = true;
    TEST_ASSERT_TRUE(bridge.pumpChain(d, start, false));
    TEST_ASSERT_EQUAL_UINT(48,t.active);
    TEST_ASSERT_EQUAL_UINT(0,t.ready);
    TEST_ASSERT_TRUE(bridge.pumpChain(d, start, false));
    TEST_ASSERT_EQUAL_UINT(1,t.ready);
    TEST_ASSERT_TRUE(t.complete(1000));
    t.started(1010,2,true);
    TEST_ASSERT_FALSE(t.complete(2000));
    TEST_ASSERT_TRUE(bridge.pumpChain(d, start, false));
    TEST_ASSERT_EQUAL_UINT(145,bridge.completed());
    uint8_t last[UartBridge::History];
    TEST_ASSERT_EQUAL_UINT(128,bridge.history(true,last));
    for(unsigned i=0;i<128;++i) TEST_ASSERT_EQUAL_UINT(17+i,last[i]);
}
void chain_megabyte() {
    ChainDriver d;
    auto start = [](auto &g) { return g.launchBridge(); };
    constexpr unsigned total = 1024 * 1024;
    unsigned produced = 0, sent = 0;
    auto value = [](unsigned i) { return uint8_t(i ^ (i >> 8) ^ (i >> 16)); };
    // Interleave the real 1 MS/s CH1 decoder with the two-slot transmitter.
    // This models data integrity and ring wrap, not interrupt deadlines.
    rx.sample(true);
    unsigned phase=0, delivered=0;
    uint8_t view[UartBridge::History], usbPacket[64];
    auto inbound = [](unsigned i) { return uint8_t((i * 17u) ^ (i >> 9)); };
    while (sent < total) {
        while (produced < total && bridge.put(value(produced))) ++produced;
        TEST_ASSERT_TRUE(bridge.pumpChain(d,start,false));
        TEST_ASSERT_TRUE(bridge.pumpChain(d,start,true));
        auto &t = *d.tx;
        const unsigned n = t.active;
        TEST_ASSERT_EQUAL_UINT(total - sent < 48 ? total - sent : 48, n);
        const auto *samples = d.table + t.slot * 512;
        for (unsigned b = 0; b < n; ++b) {
            const auto *frame = samples + 4 + b * 10;
            TEST_ASSERT_EQUAL_UINT(0,frame[0]);
            TEST_ASSERT_EQUAL_UINT(4095,frame[9]);
            unsigned byte = 0;
            for (unsigned bit=0;bit<8;++bit) if (frame[1+bit]) byte |= 1u << bit;
            TEST_ASSERT_EQUAL_UINT(value(sent++),byte);
        }
        for (unsigned pos=sent-n; pos<sent; ++pos) {
            const unsigned frame=(unsigned(inbound(pos))<<1) | 512u;
            for (unsigned bit=0; bit<10; ++bit) {
                while (phase<10000) {
                    rx.sample((frame>>bit)&1);
                    phase+=1152;
                }
                phase-=10000;
            }
        }
        TEST_ASSERT_TRUE(bridge.send(usbPacket,sizeof usbPacket,[](unsigned){return true;}));
        for (unsigned j=0; j<n; ++j) TEST_ASSERT_EQUAL_UINT8(inbound(delivered++),usbPacket[j]);
        if (sent>=256 && (sent%2880==0 || sent==total)) {
            TEST_ASSERT_EQUAL_UINT(128,bridge.history(false,view));
            for (unsigned j=0;j<128;++j) TEST_ASSERT_EQUAL_UINT8(inbound(sent-128+j),view[j]);
            TEST_ASSERT_EQUAL_UINT(128,bridge.history(true,view));
            for (unsigned j=0;j<128;++j) TEST_ASSERT_EQUAL_UINT8(value(sent-n-128+j),view[j]);
        }
        const uint32_t now = sent * 18000u;
        if (t.complete(now)) t.started(now + 100, sent, true);
    }
    TEST_ASSERT_EQUAL_UINT(total,delivered);
    TEST_ASSERT_EQUAL_UINT(total,rx.received);
    TEST_ASSERT_EQUAL_UINT(0,rx.framing+rx.overflow+rx.lostSamples+rx.queued);
    bridge.revoke(); // Final completion can precede the last foreground poll.
#ifdef OPENOSC_BRIDGE_DIAG
    TEST_ASSERT_EQUAL_UINT(total,bridge.stats.completed);
    TEST_ASSERT_EQUAL_UINT(21845,bridge.stats.chained);
    TEST_ASSERT_EQUAL_UINT(21845,bridge.stats.samples);
    TEST_ASSERT_EQUAL_UINT(0,bridge.stats.uncertain + bridge.stats.dropped + bridge.stats.starved);
#endif
}
void chain_failure() {
    struct Hardware : FakeCapture {
        ChainDriver tx;
        ChainDriver &generator() { return tx; }
    } hw;
    usb::BridgeSession<Hardware> s;
    TEST_ASSERT_TRUE(s.enter(hw));
    TEST_ASSERT_FALSE(s.mustStop(true,true,false));
    auto launch = [](auto &g, bool &) { return g.launchBridge(); };
    bridge.put(33);
    TEST_ASSERT_TRUE(s.pump<true>(false,[](auto &,bool &stale){ stale = true; return false; }));
    TEST_ASSERT_EQUAL_UINT(0,hw.tx.tx->active);
    s.clear();
    for(unsigned i=0;i<100;++i) bridge.put(i);
    TEST_ASSERT_TRUE(s.pump<true>(false,launch));
    TEST_ASSERT_TRUE(s.pump<true>(true,launch));
    hw.tx.tx->fault = true;
    TEST_ASSERT_FALSE(hw.tx.tx->complete(33));
    TEST_ASSERT_FALSE(s.pump<true>(false,launch));
    TEST_ASSERT_TRUE(s.blocked());
    s.detach();
#ifdef OPENOSC_BRIDGE_DIAG
    TEST_ASSERT_EQUAL_UINT(48,bridge.stats.uncertain);
    TEST_ASSERT_EQUAL_UINT(53,bridge.stats.dropped);
    TEST_ASSERT_EQUAL_UINT(1,bridge.stats.txError);
    TEST_ASSERT_EQUAL_UINT(0,bridge.stats.completed);
    TEST_ASSERT_EQUAL_UINT(0,bridge.stats.chained);
#endif
}
void chain_reset() {
    ChainDriver d;
    auto start = [](auto &g) { return g.launchBridge(); };
    for (unsigned i=0;i<100;++i) bridge.put(i);
    bridge.pumpChain(d,start,false);
    bridge.pumpChain(d,start,false);
    auto &t=*d.tx;
    generator::invalidateBridgeTx();
    TEST_ASSERT_FALSE(t.complete(31));
    bridge.clear();
    TEST_ASSERT_EQUAL_UINT(48,bridge.completed());
    TEST_ASSERT_EQUAL_UINT(52,bridge.dropped());
    TEST_ASSERT_EQUAL_UINT(0,bridge.uncertain());
    for (unsigned i=0;i<101;++i) bridge.put(i);
    bridge.pumpChain(d,start,false);
    bridge.pumpChain(d,start,false);
    bridge.clear();
    TEST_ASSERT_EQUAL_UINT(48,bridge.uncertain());
    TEST_ASSERT_EQUAL_UINT(105,bridge.dropped());
    bridge.put(77);
    bridge.pumpChain(d,start,false);
    TEST_ASSERT_TRUE(t.orphan);
    TEST_ASSERT_FALSE(t.complete(51));
    bridge.pumpChain(d,start,false);
    TEST_ASSERT_EQUAL_UINT(1,t.active);
    bridge.revoke();
#ifdef OPENOSC_BRIDGE_DIAG
    TEST_ASSERT_EQUAL_UINT(49,bridge.stats.uncertain);
#endif
    TEST_ASSERT_FALSE(t.complete(55));
}
#endif
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
void irq_windows() {
    generator::IrqReport r{};
    r.record(15,1015,1,1,0,0,1);
    TEST_ASSERT_EQUAL_UINT(1,r.clean);
    TEST_ASSERT_EQUAL_UINT(0,r.slowClean);
    r.record(100,1101,1,2,99,80,2); // Tick between first sequence and start.
    r.record(100,500,2,3,501,200,3); // Tick after end.
    TEST_ASSERT_EQUAL_UINT(3,r.clean);
    TEST_ASSERT_EQUAL_UINT(1,r.slowClean);
    TEST_ASSERT_EQUAL_UINT(1001,r.cleanMax);
    r.record(0xffffff00u,1027,0xffffffffu,0,10,945,0);
    TEST_ASSERT_EQUAL_UINT(1,r.nested);
    TEST_ASSERT_EQUAL_UINT(1283,r.nestedMax);
    TEST_ASSERT_EQUAL_UINT(945,r.tickAtPeak);
    TEST_ASSERT_EQUAL_UINT(1,r.slowNested);
    r.record(1,600,3,4,100,200,4);
    TEST_ASSERT_EQUAL_UINT(945,r.tickAtPeak);
    r.record(1,900,4,5,50,300,6);
    r.record(1,1500,6,8,1520,300,8);
    TEST_ASSERT_EQUAL_UINT(2,r.unknown);
    TEST_ASSERT_EQUAL_UINT(7,r.count);
    TEST_ASSERT_EQUAL_UINT(3,r.slow);
    TEST_ASSERT_EQUAL_UINT(6681,r.total);
}
void irq_session() {
    auto &p = generator::irqProbe;
    TEST_ASSERT_TRUE(p.enabled);
    p.tick(0xfffffff0u,300);
    p.finish(0,0xffffff00u,1000);
    bridge.clear();
    p.finish(1,20,150);
    bridge.revoke();
    TEST_ASSERT_FALSE(p.enabled);
    TEST_ASSERT_EQUAL_UINT(316,bridge.stats.irq.tickMax);
    TEST_ASSERT_EQUAL_UINT(316,bridge.stats.irq.tickAtPeak);
    TEST_ASSERT_EQUAL_UINT(1,bridge.stats.irq.nested);
    TEST_ASSERT_EQUAL_UINT(1,bridge.stats.irq.clean);
    TEST_ASSERT_EQUAL_UINT(693,bridge.stats.irq.average());
    bridge.revoke();
    TEST_ASSERT_EQUAL_UINT(2,bridge.stats.irq.count);
    TEST_ASSERT_TRUE(bridge.bind(rx,bank,sizeof bank));
    TEST_ASSERT_EQUAL_UINT(0,bridge.stats.irq.count);
    bridge.revoke();
    TEST_ASSERT_EQUAL_UINT(0,bridge.stats.irq.average());
    TEST_ASSERT_EQUAL_UINT(0,bridge.stats.irq.tickMax);
}
#endif
#ifdef OPENOSC_BRIDGE_UI_DIAG
void timing_windows() {
    using T = ui::BridgeTiming;
    T m;
    m.begin();
    m.key(8,false);
    m.syncBegin(1); m.syncEnd(2); m.drawEnd(3);
    m.key(40,true);
    m.key(15,true);
    m.rxGap.sample(m,0xfffffff0u,&T::Peaks::rx);
    m.syncBegin(0xfffffff2u);
    m.syncEnd(2);
    m.drawEnd(10);
    m.rxGap.sample(m,20,&T::Peaks::rx);
    m.syncBegin(40); m.syncEnd(45); m.drawEnd(50);
    m.rxGap.sample(m,60,&T::Peaks::rx);
    TEST_ASSERT_EQUAL_UINT(3,m.keys);
    TEST_ASSERT_EQUAL_UINT(40,m.keyMax);
    TEST_ASSERT_EQUAL_UINT(1,m.peak[T::Key].frames);
    TEST_ASSERT_EQUAL_UINT(16,m.peak[T::Key].sync);
    TEST_ASSERT_EQUAL_UINT(8,m.peak[T::Key].draw);
    TEST_ASSERT_EQUAL_UINT(24,m.peak[T::Key].render);
    TEST_ASSERT_EQUAL_UINT(36,m.peak[T::Key].rx);
    TEST_ASSERT_EQUAL_UINT(40,m.peak[T::Next].rx);
    TEST_ASSERT_EQUAL_UINT(1,m.peak[T::Other].frames);
    m.syncBegin(90); m.stop(); m.syncEnd(300); m.drawEnd(400);
    TEST_ASSERT_EQUAL_UINT(2,m.peak[T::Other].render);
}
void timing_session() {
    auto &m = ui::bridgeTiming;
    ChainDriver d;
    for (unsigned i=0;i<60;++i) bridge.put(i);
    TEST_ASSERT_TRUE(bridge.pumpChain(d,[](auto &g){return g.launchBridge();},false));
    TEST_ASSERT_FALSE(d.tx->complete(0));
    rx.peak=4210;
    bridge.revoke();
    bridge.revoke(true);
    TEST_ASSERT_TRUE(m.ready && !m.active);
    TEST_ASSERT_EQUAL_UINT(4210,m.dma);
    TEST_ASSERT_EQUAL_UINT(1,m.noReady);
    TEST_ASSERT_EQUAL_UINT(48,m.completed);
    TEST_ASSERT_EQUAL_UINT(12,m.dropped);
    TEST_ASSERT_EQUAL_UINT(0,m.fault);
    TEST_ASSERT_TRUE(bridge.bind(rx,bank,sizeof bank));
    TEST_ASSERT_TRUE(!m.ready && m.active);
    TEST_ASSERT_EQUAL_UINT(0,m.noReady);
}
#endif
int main() {
    UNITY_BEGIN();
#ifdef OPENOSC_BRIDGE_UI_DIAG
    RUN_TEST(timing_windows);
    RUN_TEST(timing_session);
#endif
#ifdef OPENOSC_BRIDGE_IRQ_DIAG
    RUN_TEST(irq_windows);
    RUN_TEST(irq_session);
#endif
#ifdef OPENOSC_BRIDGE_CHAIN
    RUN_TEST(chain_formats);
    RUN_TEST(chain_order);
    RUN_TEST(chain_megabyte);
    RUN_TEST(chain_failure);
    RUN_TEST(chain_reset);
#endif
#ifdef OPENOSC_BRIDGE_DIAG
    RUN_TEST(render_tx);
    RUN_TEST(restart_intervals);
    RUN_TEST(diagnostic_snapshot);
#endif
    RUN_TEST(monitor_ring);
    RUN_TEST(terminal_lines);
    RUN_TEST(monitor);
#if OPENOSC_BOARD == 703
    RUN_TEST(carousel);
#endif
    RUN_TEST(tx_stream);
    RUN_TEST(tx_reset_and_failure);
    RUN_TEST(tx_encoding);
    RUN_TEST(lifecycle);
    RUN_TEST(rollback_and_fault);
    RUN_TEST(continuous_frames);
    RUN_TEST(stop_guard);
    RUN_TEST(idle_gate);
    RUN_TEST(format);
    RUN_TEST(ownership);
    RUN_TEST(literal_commands_and_session_reset);
    RUN_TEST(backpressure);
    RUN_TEST(wrapped_input_and_short_packet);
    RUN_TEST(unfinished_scpi);
    return UNITY_END();
}
