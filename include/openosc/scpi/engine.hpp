#pragma once
#include "openosc/screenshot/bmp.hpp"
#include "openosc/scpi/backend.hpp"
#include "openosc/scpi/parser.hpp"
#include "openosc/scpi/header.hpp"
#include "openosc/scpi/errors.hpp"

namespace openosc::scope { class Measurements; }
namespace openosc::scpi {
class Engine final : private BlockSink {
public:
    // Bound of a generator operation's wait (above generator::ModuleLink::ExchangeMs, checked in generator.cpp).
    static constexpr uint32_t GeneratorMs = 6000;
    // Bound of a DMM operation's wait (function, AUTO, range: above their own deadlines, checked in meter.cpp).
    static constexpr uint32_t OperationMs = 8000;
    // The transport of the engine's session. Only a USB session (USBTMC, or the CDC port while the USB host
    // has it) may stage and install firmware (MMEM:UPLoad, SYST:RECovery:INSTall): those answer -203 in any
    // other, such as the Wi-Fi/BLE module's (companion::Link), whose clients are not authenticated.
    enum class Transport : uint8_t { Other, Usb, Companion };
    explicit Engine(Backend &backend, Transport transport = Transport::Other) : backend_(backend), transport_(transport) {
        parser_.sink(this);
    }
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;
    bool feed(uint8_t byte, uint32_t now);
    bool endMessage(uint32_t now);
    void poll(uint32_t now);
    size_t read(uint8_t *output, size_t capacity);
    size_t readBurst(uint8_t *output, size_t capacity); // Foreground: may fill one additional waveform slice.
    size_t available() const;
    void reset(); // Bus clear/disconnect drops the session, never the acquisition.
    // The session changes hands (InstrumentUsb lends the CDC engine to the wireless link): after reset().
    void transport(Transport transport) { transport_ = transport; }
    bool canDetach() const {
        return !parser_.hasInput() && !inputPending_ && !inputHeld_ && !available() && !more() &&
               !fileBinary_ && !fileClosePending_ && !upload_ && !measuring_ && !waitingDecode_ &&
               !waitingWaveform_ && !waitingReading_ && !waitingOperation_ && !waitingGenerator_ &&
               completion_ == Completion::None;
    }
    bool usbSession() const { return transport_ == Transport::Usb; }
    // USBTMC aborts drop one direction only: the command being received, or the pending output
    // (response, waveform block, a waiting *OPC?/reading/waveform). Errors and settings stay.
    void abortInput();
    void discardOutput();
    uint8_t statusByte() const;
    uint32_t outputGeneration() const { return generation_; } // Moves when pending output is dropped (reset, discard).
    bool expire(uint32_t now); // Output left unread 10 s is dropped (-410); true: output pending.
    void idle(uint32_t now); // Instead of poll() (no host, failed recovery): expire(); 10 s idle frees the lease and jobs.
    // Release the host's record for a capture change. Unread data from a lost record is padded (-230).
    void yieldFrame();
    void closeFile(); // Foreground cleanup after a transfer, abort, or USB stop.
    void refill() { fillStage(); } // Foreground file refill after output, so the background pass can send it.
    size_t unstaged() const; // Reply bytes owed by a foreground producer, including its final LF.
    bool more() const { return unstaged() != 0; }
private:
    bool common(const Command &command);
    bool scopeStateCommand(const Command &command);
    bool scopeCommand(const Command &command);
    bool analysisDataCommand(const Command &command);
    void openAnalysisBlock(const char *metadata, unsigned bytes);
    bool channelCommand(const Command &command);
    bool waveformCommand(const Command &command);
    bool meterCommand(const Command &command) { return meterSystemCommand(command) || meterProfileCommand(command); }
    bool meterSystemCommand(const Command &command);  // SYSTem:DMM:... (meter.cpp).
    bool meterProfileCommand(const Command &command); // The DMM profile's own: CONF:..., MEAS?, READ?, FUNC?, AUTO, RANG...
    bool meterPrefixed(const Command &command);       // DMM:<profile command>, the profile command's name in parallel.
    bool meterHoldCommand(const Command &command); // SYSTem:DMM:HOLD:MODE ... :STATe? (meter.cpp).
    // The profile this session answers as (SYST:PROF?, unprefixed commands, *IDN? with the legacy identity):
    // the measurement, or while SYSTem:PARallel is on the one it had when parallel went on (SYST:MODE then
    // changes only the screen).
    bool meterProfile() const { return parallelLatched_ ? parallelMeter_ : backend_.multimeter(); }
    const char *profileModel() const;     // The profile's legacy model: DS1052 or XDM1041 (GitHub #551).
    [[gnu::noinline]] void identify();    // *IDN?: the board, or with usb.legacy_identity profileModel().
    // The scope runs (its commands, SINGle in *OPC?): its own profile, or parallel.
    bool scopeRuns() const { return parallelLatched_ || !backend_.multimeter(); }
    void followParallel(); // Latches the profile when parallel goes on (here or in another session), drops it when off.
    bool generatorCommand(const Command &command);
    bool arbitraryCommand(const Command &command); // SOURce:ARBitrary: and SOUR:FUNC ARB's frequency (arbitrary.cpp).
    bool uploadCommand(const Command &command);    // MMEMory:UPLoad: (upload.cpp).
    // BlockSink (engine.cpp): a block goes to its command's stage as it comes. MMEM:UPL:DATA's to upload_
    // (upload.cpp), SOUR:ARB:DATA's to the backend's (arbitrary.cpp).
    int16_t blockBegin(const Command &command, uint32_t bytes) override;
    int16_t uploadBegin(const Command &command, uint32_t bytes);
    int16_t arbitraryBegin(const Command &command, uint32_t bytes);
    void blockByte(uint8_t byte) override { if (upload_) upload_[uploadAt_++] = byte; else backend_.arbitraryByte(this, byte); } // Within uploadBegin's length.
    void blockAbort() override { dropBlock(); }
    void dropBlock() { endUpload(); backend_.arbitraryAbort(this); } // A taken block's stage, with the input that held it.
    // SOUR:ARB:DATA?: the loaded waveform as a definite block (Backend::arbitraryRead), pinned to its revision.
    bool arbitraryBinary_ = false;
    uint32_t arbitraryRevision_ = 0, arbitraryAt_ = 0, arbitraryBytes_ = 0;
    bool decodeCommand(const Command &command); // DECode: (decode.cpp).
    // DECode: settings (decode_settings.cpp): the framing nodes, and STATe/PROTocol set (state: STATe).
    bool decodeSettingsCommand(const Command &command);
    void decodeSwitch(const Command &command, bool state);
    void decodeApply(const decoding::Settings &settings); // Valid as a whole (else -221), then the backend's.
    bool systemCommand(const Command &command); // Idle settings and MMEMory: (system.cpp), either profile.
    bool settingsCommand(const Command &command); // SYSTem:SET, SYSTem:SET?, SYSTem:SET:KEYS? (settings.cpp), either profile.
    // Menus (GitHub #333, menu.cpp): <menu>:CONTrol[:OPTions], the layouts and colours, ANAL:ACT and
    // BODE:ACT, each in the profile whose menus they are. menuQuery: a header whose query takes the row
    // as its argument (dispatch's queryArgument).
    bool menuCommand(const Command &command);
    static bool menuQuery(const char *header);
    void menuRows(const Command &command, Menu menu, bool options);
    void menuOptions(Menu menu, const char *name, const char *start);
    void endFile();
    // MMEM:DATA?: FatFs read in the foreground only (USB's background pass runs inside FAT writes).
    void fillStage();
    static constexpr size_t StageBytes = 512; // A FAT sector a refill.
    // One of two ITCM stages (system.cpp); null: both in use. Owners: an engine for its output (MMEM:DATA?,
    // the peak stream) and its &upload_ for an upload block, each holding at most one.
    static uint8_t *claimStage(const void *owner);
    static void releaseStage(const void *owner);
    bool fileDone() const { return !fileBinary_ || (fileRead_ == fileBytes_ && stageAt_ == stageEnd_); }
    bool fileBinary_ = false, fileClosePending_ = false;
    uint32_t fileRead_ = 0, fileBytes_ = 0;
    uint8_t *stage_ = nullptr; uint16_t stageAt_ = 0, stageEnd_ = 0;
    // MMEM:UPL:DATA's block (uploadAt_ of it received): its stage from uploadBegin until its command has
    // written it to the file, or the block is dropped.
    uint8_t *upload_ = nullptr; uint16_t uploadAt_ = 0;
    void endUpload() { if (upload_) releaseStage(&upload_); upload_ = nullptr; uploadAt_ = 0; }
    void endDecode();                           // The CSV export lets go (reset, abort, done).
    void dispatch(const Command &command);
    void reply(const char *format, ...);
    void number(double value);
    void error(int16_t code, bool query = false);
    bool argument(const Command &command, double &value, Header::Unit unit = Header::Unit::Scalar);
    bool boolean(const Command &command, bool &value);
    static bool voltageRange(double millivolts, unsigned &index);
    // A channel's values, as read: amperes for a current probe (GitHub #324), else volts.
    static Header::Unit channelUnit(scope::ProbeKind kind) {
        return kind == scope::ProbeKind::Current ? Header::Unit::Current : Header::Unit::Voltage;
    }
    bool apply(const ScopeRequest &request, bool level = false); // level: its trigger level set (Backend::setTrigger).
    const scope::FrameView *frame(bool refresh = false);
    void meterReading(bool secondary);
    void waitOperation();
    // The generator's own operation (the ZT706S module answers ~0.6 s after a command): commands wait,
    // a missing acknowledge or a stuck UART is -240; the ZT703S is never Busy. Bound: GeneratorMs.
    void waitGenerator();
    Backend &backend_;
    Transport transport_;
    Parser parser_;
    ErrorQueue errors_;
    uint32_t generation_ = 0;
    static constexpr size_t ReplyBytes = 256;
    struct ScopeReply { size_t size = 0; bool failed = false; };
    ScopeReply *scopeReply_ = nullptr;
    char response_[320]{}; // The grouped scope settings also use the tail.
    size_t responseSize_ = 0, responseAt_ = 0;
    // Preamble type and log2(bytes per point). ENV/VIEW always use Peak, POIN 0 always uses Stride for DATA/FRAME.
    enum class PointMode : uint8_t { Stride = 0, Peak = 1, Mean = 2 };
    enum class WaveQuery { Data, Envelope, Preview };
    PointMode pointMode(WaveQuery query) const {
        return query != WaveQuery::Data ? PointMode::Peak : wavePoints_ ? waveMode_ : PointMode::Stride;
    }
    struct Segment { uint32_t first = 0, stride = 1, count = 0, end = 0; unsigned channel = 0; };
    Segment segments_[2];
    unsigned segmentCount_ = 0, segmentAt_ = 0;
    uint32_t pointAt_ = 0, binaryBytes_ = 0, binarySent_ = 0;
    PointMode streamMode_ = PointMode::Stride;
    // Reduce whole buckets in bounded foreground slices. read() only copies staged bytes.
    static constexpr uint32_t WaveSliceSamples = 32768; // Maximum points scanned in a foreground pass.
    uint8_t *waveStage_ = nullptr; uint16_t waveAt_ = 0, waveEnd_ = 0;
    void fillWave();
    template<bool Mean> void fillBuckets(const scope::FrameView &frame, size_t capacity);
    void endWave();
    bool waveMore() const { return binary_ && waveStage_ && binarySent_ + uint32_t(waveEnd_ - waveAt_) < binaryBytes_; }
    // The record a block, its wait or an analysis job is pinned to: another one (or none) pads the
    // block or ends the job with -230.
    uint32_t pinnedSequence_ = 0; uint64_t pinnedTimestamp_ = 0;
    void pin(const scope::FrameMetadata &m) { pinnedSequence_ = m.sequence; pinnedTimestamp_ = m.timestampUs; }
    bool pinned(const scope::FrameView *f) const { return f && f->valid() && f->metadata().sequence == pinnedSequence_ && f->metadata().timestampUs == pinnedTimestamp_; }
    void lostBlock(); // The pinned record went mid-block: zeros complete it, -230, the lease goes.
    bool prepareBlock(const scope::FrameMetadata &m, WaveQuery query = WaveQuery::Data);
    void openBlock();
    bool preamble(const scope::FrameMetadata &m, unsigned channel, bool exact, char *out, size_t size,
                  WaveQuery query = WaveQuery::Data) const;
    bool measured(const scope::Measurements &values, bool clipped, unsigned channel, char *out, size_t size); // WAV:MEAS?'s reply.
    void counterFallback(scope::Measurements &values, const scope::FrameMetadata &metadata, uint32_t points) const; // GitHub #171.
    // WAV:MEAS? and WAV:TONE? share the analysis workspace. Each session keeps its arguments
    // across retries while waiting for the workspace or the leased record.
    static constexpr uint32_t MeasureMs = 10000; // A job's bound (then -230); another session waits to its bound + 1 s.
    enum class Analysis : uint8_t { Screen, Record, Tone };
    Analysis analysis_ = Analysis::Screen;
    bool measuring_ = false;
    uint16_t measureColumns_ = 0; // SCReen: the plot's columns, taken with the query's basis.
    uint32_t ownerUntil_ = 0; // A wait for another session's job ends here (0: none this query).
    double toneHz_ = 0;
    void stepMeasure();
    void stepTone(const scope::FrameView &frame);
    void endMeasure();
    static constexpr uint32_t EnvelopeBuckets = 1500, PreviewBuckets = 320, MaxPreviewBuckets = 1024;
    uint32_t waveBuckets_ = 0; // WAV:ENV?/VIEW? buckets of the query being served.
    PointMode waveMode_ = PointMode::Stride; // Session preference, independent of the current block.
    uint32_t padding_ = 0; // Zeros still owed to an announced block whose source went (then -230).
    uint32_t waveStart_ = 1, waveStop_ = 0, wavePoints_ = 0; // wavePoints_: WAV:POIN (0: every point).
    // Bits 0 and 1 track channel preambles. A revoked snapshot cannot be continued
    // with a different acquisition, even when only one channel was read so far.
    static constexpr unsigned SnapshotLost = 1U << 2;
    unsigned waveChannel_ = 0, preambleChannels_ = 0;
    bool binary_ = false, suffix_ = false, profile_ = false, profileKnown_ = false;
    // SYSTem:PARallel as this engine follows it; kept across reset(): a new session in parallel gets
    // the same profile until it goes off.
    bool parallelLatched_ = false, parallelMeter_ = false;
    enum class Completion { None, Wait, Event, Query };
    Completion completion_ = Completion::None;
    bool waitingOperation_ = false, waitingReading_ = false, secondary_ = false;
    bool waitingWaveform_ = false, waitingGenerator_ = false;
    const char *pendingWave_ = "DATA"; // Short header of the WAV query waiting for a frame.
    void waitFrame(const char *query, bool fresh = false); // On expiry send NAN and queue -230.
    uint32_t generatorDeadline_ = 0;
    uint32_t readingSequence_ = 0, deadline_ = 0, now_ = 0, inputAt_ = 0, frameAt_ = 0, outputAt_ = 0;
    bool inputPending_ = false, inputHeld_ = false;
    // DECode:DATA?: only the export's ticket and the block's progress (the stream itself is the
    // decoder's, in its workspace): measured first (waitingDecode_), then sent as a definite block.
    uint32_t decodeTicket_ = 0, decodeTotal_ = 0, decodeSent_ = 0;
    bool decodeBinary_ = false, waitingDecode_ = false;
    bool screenBinary_ = false; // DISP:DATA?: the BMP from Backend::screenRead, screenAt_ of ScreenBytes sent.
    uint32_t screenTicket_ = 0; // This engine's DISP:DATA? lease of the preview buffer (0: none; Backend::screenEnd).
    void endScreen();
    uint32_t screenAt_ = 0;
    static constexpr uint32_t ScreenBytes = BmpImage::FileBytes;
    uint8_t ese_ = 0, sre_ = 0;
    uint32_t generatorFaults_ = 0; // generator::Snapshot::faults as last seen (Engine::poll).
    bool generatorFaultsKnown_ = false;
};
} // namespace openosc::scpi
