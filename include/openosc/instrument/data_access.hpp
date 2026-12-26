#pragma once
#include "openosc/bridge_rate.hpp"
#include "openosc/acquisition/uart_rx.hpp"
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
#include "openosc/usb/uart_bridge.hpp"
#include "openosc/bridge_detect.hpp"
#endif
#include "openosc/instrument/frame_hosts.hpp"
#include "openosc/acquisition/analysis.hpp"
#include "openosc/acquisition/trigger_level.hpp"
#include "openosc/acquisition/sample_plan.hpp"
#include "openosc/acquisition/interleave.hpp"
#include "openosc/board/current.hpp"
#include "openosc/calibration/interleave_measurement.hpp"
#ifdef OPENOSC_INTERLEAVE_PROBE
#include "openosc/acquisition/interleave_probe.hpp"
#endif
#include "openosc/acquisition/capture.hpp"
#include "openosc/acquisition/store.hpp"
#include "openosc/acquisition/background_reader.hpp"
#include "openosc/acquisition/request.hpp"
#include "openosc/acquisition/rolling.hpp"
#include "openosc/acquisition/arena.hpp"
#include "openosc/acquisition/pulse_counters.hpp"
#include "openosc/board/drivers.hpp"
#include "openosc/data/recorders.hpp"
#include "openosc/instrument/mode.hpp"
#include "openosc/instrument/clock_suspend.hpp"
#include "openosc/measurement/dmm/packet.hpp"
#include "openosc/measurement/dmm/uart_dma.hpp"
#include "openosc/measurement/dmm/function.hpp"
#include "openosc/measurement/dmm/link_watchdog.hpp"
#include "openosc/measurement/dmm/meter_commands.hpp"
#include "openosc/measurement/dmm/exit_voltage.hpp"
#include "openosc/measurement/dmm/ranges.hpp"
#include "openosc/measurement/dmm/sensor_switch.hpp"
#include "openosc/calibration/zero_operation.hpp"
#include "openosc/calibration/zero_file.hpp"
#include "openosc/calibration/zero_selection.hpp"
#include "openosc/calibration/zero_calibration.hpp"
#include "openosc/calibration/pwm_file.hpp"
#include "openosc/calibration/pwm_zero_calibration.hpp"
#include "openosc/calibration/gain_calibration.hpp"
#include "openosc/calibration/gain_file.hpp"
#include "openosc/calibration/interleave_file.hpp"
#if OPENOSC_BOARD == 703
#include "openosc/calibration/interleave_match_file.hpp"
#endif
#include "openosc/calibration/scope_calibration.hpp"
#include "openosc/storage/storage_admission.hpp"

namespace openosc {
class DataAccess : private calibration::ZeroInstrument, private generator::BusClient, private StorageAdmission::Capture {
  public:
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    UartRx rx;
    BridgeRate bridgeRate;
    bool uartReceive(bool start);
    bool bridgeAvailable() const;
    bool beginBridge() { return beginBridgeCapture(false); }
    BridgeDetect detect;
    void startDetect();
    bool cancelDetect();
    bool detectOwned() const { return detectOwned_; }
    bool bridgeQuiet(uint32_t now);
    bool bridgeTailHigh() const;
    bool endBridge();
    bool bridgeOwned() const { return bridgeLease_.valid(); }
    usb::UartBridge *bridgeStream();
#ifdef OPENOSC_BRIDGE_DIAG
    usb::UartBridge::Statistics &bridgeStats() { return bridge_.stats; }
#endif
#endif
    explicit DataAccess(Filesystem &fs);
    ~DataAccess() { StorageAdmission::detach(this); }
    DataAccess(const DataAccess &) = delete;
    DataAccess &operator=(const DataAccess &) = delete;
    // factoryRecord: how the factory calibration record is read (the settings' choice, read at boot
    // only: SYST:CAL:FACT:FORM? reports this one, not a later Reload settings).
    bool initialize(MeasurementMode view, FactoryRecordPolicy factoryRecord = FactoryRecordPolicy::Auto);
    FactoryRecordPolicy factoryRecordPolicy() const { return factoryRecordPolicy_; }
    // Calibration files set aside (archived *.bad) by their last load, at boot or Reload: invalid or
    // bound to another factory record (an identity that changed with the record's format).
    enum CalibrationFiles : unsigned { ZeroJson = 1, PwmJson = 2, GainJson = 4, InterleaveJson = 8 };
    unsigned calibrationArchived() const;
    bool select(MeasurementMode view);
    void noteFrameDemand(uint32_t now) { frameRequestedAt_ = now; capturePaused_ = false; }
    // Skips capture restarts while nothing consumes frames; a recent frame request overrides it.
    bool fullRateCapture() const { return configuration_.samplesPerSecond.value() >= FullRateSamples; }
    void pauseCapture(bool pause,uint32_t now) { capturePaused_ = pause && uint32_t(now-frameRequestedAt_)>=FrameDemandMs; }
    bool capturePaused() const { return capturePaused_; }
    bool captureQuieted() const { return usbQuiet_; }
    bool configureScope(const ScopeRequest &request);
    // While held: keeps the record and applies the configuration at the next RUN.
    bool stageScope(const ScopeRequest &request);
    // Leaves HOLD and applies the request as one step: a refusal keeps the record, HOLD and settings.
    bool resumeScope(const ScopeRequest &request);
    bool scopeSingleDone() const { return singleDone_; }
    uint32_t scopeHoldReleases() const { return holdReleases_; }
    // AutoSetup: retain() keeps the frame on show (HOLD or the last RUN frame) where it lies while
    // trials() capture into the separate trial area; restoreHeldScope() puts it back in HOLD
    // with its settings, releaseRetained() gives its memory back when it is no longer wanted.
    bool retainScope();
    void scopeTrials(bool trials) { trials_ = trials; }
    void releaseRetained();
    bool restoreHeldScope(const ScopeRequest &request);
    scope::AcquisitionArena &scopeArena() { return arena_; }
    const scope::AcquisitionArena &scopeArena() const { return arena_; }
    const ScopeRequest &scopeRequest() const { return request_; }
    // The acquisition the current request plans (per-channel points, rate, layout); a frame's own
    // metadata says what it actually holds. In HOLD this is the plan of the next RUN.
    const scope::FrameMetadata &scopeMetadata() const { return configuration_; }
    // What a channel's samples would mean under `request`, without applying anything.
    scope::ChannelMetadata scopeChannelFor(const ScopeRequest &request, unsigned channel) const;
    // consume=false: a look that leaves the frame unseen (it is not released for capture).
    bool acquireScope(scope::FrameLease &lease, bool consume = true);
    void skipScopeDisplayFrame();
    // The record on show (`shown`: its metadata as the view has it), while its memory still holds it,
    // annotated with the trigger it was shown with: the view moves it again when acquireScope gives
    // nothing (Normal or Single waiting, issue #89). No other reader takes a record this way.
    bool acquireShownScope(scope::FrameLease &lease, const scope::FrameMetadata &shown);
    // A record in the store (the one on show, or a newer one the view takes next): with none, a
    // waiting capture took the shown record's memory and the view cannot be projected again.
    bool scopeRecordStored() const { return store_.hasFrame(); }
    // The record on display, leased for readouts computed beside the waveform (ReadoutScheduler).
    // DataAccess revokes it itself before anything that needs that memory or a new capture
    // (configuration, HOLD/RUN, retain, zero, measurement change, shutdown), so nobody has to wait
    // for a background task; each revocation advances readoutRevision().
    const scope::FrameView *readoutFrame(uint32_t sequence);
    void releaseReadout();
    uint32_t readoutRevision() const { return readoutRevision_; }
    // The protocol decoder's job keeps its own lease of the record on show (RUN Complete, HOLD): it is
    // revoked with the readout's, before anything that needs that memory or a new capture.
    void attachBackground(scope::BackgroundReader *reader) { background_ = reader; }
    uint32_t scopeReaders() const { return store_.readers(); }
    // For one-shot actions: the newest record may still be copying when a key arrives.
    bool acquireScopeWait(scope::FrameLease &lease, uint32_t timeoutMs = 120);
    void holdScope(bool hold);
    // RUN (SCPI RUN, the HOLD key, leaving X-Y): leaves HOLD. Settings staged in HOLD (stageScope) go
    // through the transactional resumeScope: the old plan's record and capture are withdrawn and the
    // first record is the staged plan; a refusal (a reader still holds the record, the capture refuses)
    // keeps HOLD, its record and the staged settings. Without staging the acquisition goes on as it was.
    bool runScope();
    // TFOR: a new record of the current capture without waiting for an edge, cut at the force point
    // with its pre- and post-trigger parts filled (FrameMetadata::forced; `triggered` only when an
    // edge the settings ask for is in it). Single completes on it, Normal shows it, Auto too; the
    // trigger settings stay. A capture still filling its pre-trigger part, waiting for memory or
    // restarting after a fault takes the force when it can (bounded by that capture). True when a
    // record is on the way (Roll runs free and needs none); false: not running (not Scope, HOLD,
    // Single done, zero, AutoSetup, shutdown).
    bool forceScope();
    bool scopeHeld() const { return scopeHeld_; }
    // HOLD waits for the running capture's record (one slot, at most HoldWaitMs): deferrable writes
    // (background saves, the boot guard's confirmation) wait too, so their NOR transfers do not stop
    // that capture and leave HOLD empty.
    bool scopeHoldPending() const { return holdPending_; }
    // usb::QuietClient's call (usb_quiet.cpp, through the controller's adapter): while a host
    // enumerates, a fast capture stops and fast ones do not start; true once that holds. Apart from
    // the overlay pause (pauseCapture): frame demand never ends it.
    bool quietCapture(bool quiet);
    void softCapture(bool on) { capture_.softStart(on); } // Fast captures start gradually (usb::ClockPolicy).
#ifdef OPENOSC_GD32H737
    // PNG encoding and NOR writes can stall the AXI bus with live ADC DMA and USB.
    bool pauseForScreenshot(bool pause);
#endif
    // TRIG:STAT? WAIT and the trigger indicator (Normal, Single): from the arm until a record is
    // accepted, and again once the running capture has waited TriggerWaitMs for an edge with its gate
    // Armed (followTriggerWait). Auto: never. HOLD and a finished Single read STOP (scopeHeld).
    bool scopeWaiting() const { return triggerWaiting_; }
    bool scopeTriggered() const { return acceptedTriggered_; } // The last accepted frame held its trigger edge.
    // Records of a real trigger since start (GitHub #169, Wake on measurement): a serial that steps
    // once for each fresh live record serviceScopeFrames accepts with its trigger edge (Auto, Normal
    // or a Single that triggered), never for an Auto timeout, a forced record, Roll, an internal
    // capture (AutoSetup trials, zero calibration, the interleave offset measurement) or a record
    // from before the latest arm, entry, setting change, HOLD or RUN (triggerFloor_). Modular: the
    // reader keeps its last value and compares. Apart from scopeTriggered (TRIG:STAT?), unchanged.
    uint32_t scopeTriggerEvents() const { return triggerEvents_; }
    // A physical F1-F4: one group key (dmm::MeterCommands::pressGroup), the statistics restart; what the
    // controller does is read from its packets. SCPI and the restore select a function instead.
    bool sendDmmGroup(dmm::CommandGroup group);
    bool selectDmmFunction(dmm::Function function);
    // The temperature's settings. A thermocouple and an RTD (GitHub #641) read different DMM functions: while a
    // temperature is shown the DMM follows a change of sensor, once a command under way has ended.
    void configureMeterTemperature(const dmm::TemperatureSettings &settings);
    // AUTO/RANGE (pressDmmRange, setDmmAuto, setDmmRange, stepDmmRange) only where the function shown
    // has ranges (dmm::Ranges::selectable): elsewhere refused at once, nothing sent, nothing busy.
    bool dmmRanged() const { return !meter_.thermocouple() && dmm::Ranges::selectable(dmm::Functions::identify(meter_.latest())); }
    // The physical AUTO/RANGE key as the factory's KEY5 (dmm::RangeStroke, one held state): its
    // qualified press sends 20 20 and opens the stroke (a NextRange command, refused while busy);
    // releaseDmmRange(true), let go within the factory's 500 ms window, ends it with 21 21; (false), let go
    // later, ends it with nothing; each holdDmmRange (2 s, then every 2 s held) sends 22 22, the first
    // making the command Auto. Without an open stroke (its press refused or taken by a wake) release and
    // hold do nothing. A press needs a fresh reading of this DMM session (MeterCommands::FreshUs).
    // closeDmmRange: the context took the key (a panel, Remote, an input overflow): within the window
    // its 21, later nothing; its command cancelled, never confirmed.
    bool pressDmmRange();
    bool releaseDmmRange(bool sendRelease);
    bool holdDmmRange();
    bool dmmRangeOpen() const { return dmm_.rangeOpen(); }
    void closeDmmRange();
    // Auto: a synthetic hold (20, 22 HoldGapMs later); Manual: a synthetic short stroke (20, 21).
    bool setDmmAuto(bool automatic);
    // The manual HOLD (and the DMM's own, released by its key); off also ends a mode's cycle.
    bool holdMeter(bool held);
    // Delayed/Stable/Auto (dmm::HoldDetector): the cycle armed now (false outside the DMM, in Manual,
    // under the manual HOLD), cancelled; settings applied (cancels a cycle, never arms one). Leaving
    // the DMM cancels it.
    bool armMeterHold();
    void cancelMeterHold() { meter_.cancelHold(); }
    void configureMeterHold(const dmm::HoldSettings &settings) { meter_.configureHold(settings); }
    bool relativeMeter(bool enabled);
    bool setDmmRange(unsigned index);
    bool stepDmmRange(int direction);
    bool serialMeter(bool enabled);
    const board::DmmSerialOutput &meterSerial() const { return serial_; }
    bool dmmBusy() const { return dmm_.busy(); }
    bool dmmFunctionPending() const { return sensorSwitch_.pending() || dmm_.functionPending(meter_.latest()); }
    // DMM chip restarts that brought it back (dmm::LinkWatchdog); its function is then lost.
    uint32_t dmmRestarts() const { return watchdog_.restarts(); }
    uint32_t dmmReselects() const { return watchdog_.reselects(); } // Powered again in its default function, silently.
    DataStatus dmmCommandStatus() const { return dmm_.status(); }
    i18n::TextId dmmCommandName() const { return dmm_.operation(); }
    DataStatus dmmSelectionStatus() const { return dmm_.selectionStatus(); }
    bool recordScope(ScopeRecorder::Format format);
    ScopeRecorder &scopeRecorder() { return recorder_; }
    bool scopeRecording() const { return recordPending_ || recorder_.busy(); }
    DataStatus scopeRecordStatus() const { return recordStatus_; }
    DmmCsvLogger &meterLogger() { return logger_; }
    // DMM session logging (GitHub #144): starts on the DMM's current reading (its function, the
    // DMM's own REL) at nowUs(); every later decoded packet goes to it, as to the per-packet log. It
    // ends on stop, its duration, leaving the DMM (activate) and at shutdown (beginShutdown), each
    // committed by poll(). False: not in the DMM, no reading, or the recorder's status() says why.
    bool startMeterSession(const dmm::LogSettings &settings);
    void stopMeterSession() { session_.stop(timeUs_, dmm::LogEnd::Manual); }
    const DmmSessionRecorder &meterSession() const { return session_; }
    DmmSessionRecorder &meterSession() { return session_; }
    uint32_t scopeCaptures() const { return capture_.completed(); }
    // The Wireless Module's turn on the bus (Link::poll): true when no fast capture runs now.
    bool companionWindow(bool stopping, bool starved);
    // The newest frame a reader is given (acquireScope's rule): finite records and Roll snapshots
    // alike, once serviceScopeFrames accepted them (Auto, an edge, forced). Takes no lease.
    uint32_t scopeFrameSequence() const { return acceptedSequence_; }
    // When the full record became available, on the same monotonic clock as DMM packets.
    uint64_t scopeFrameTimeUs() const {
        const uint64_t age = uint64_t(uint32_t(previousTick_ - acceptedAt_)) * 1000;
        return age <= timeUs_ ? timeUs_ - age : 0;
    }
    // The USB sessions' claims on the accepted record on show (FrameHosts): their backends report
    // demand and what they leased; reserveCapture keeps an owed record's memory.
    FrameHosts &frameHosts() { return frameHosts_; }
    scope::CaptureProgress scopeProgress() const { return capture_.progress(); }
    scope::CounterSnapshot scopeCounters() const;
    // Analyze > Display > Frequency counter, CH1 below 5 kHz (GitHub #173): false (Gate) keeps TIM2
    // on its ETR count with no interrupt; true times a slow CH1 by its edges (PulseCounters). Cheap
    // to repeat. A counter stop (calibration, clock change, another view) returns CH1 to its gate; the
    // choice stays. HOLD leaves the counters running.
    void timeScopeCounter(bool timed) { counters_.timed(timed); }
    // hardware: the offset PWM itself (scope_pwm.json), else the software zero (scope_zero.json).
    bool calibrateZero(uint32_t now,bool hardware=false);
    // The gain of one channel and range against `referenceVolts` at its probe tip (scope_gain.json).
    // Refused before anything changes when that reference cannot give a usable span (InvalidArgument,
    // see gainSpan) or as calibrateZero refuses. Then: proceedGain once the reference is on the tip,
    // acceptGain to save the result (cancelZero drops it).
    DataStatus calibrateGain(uint32_t now,unsigned channel,unsigned range,double referenceVolts);
    bool gainSpan(unsigned channel,unsigned range,double referenceVolts,double &codes) const;
    bool proceedGain(uint32_t now) { return gainRunning() && gain_.proceed(now); }
    bool acceptGain() { return gainRunning() && gain_.accept(); }
    bool gainRunning() const { return zeroBusy() && &zeroOperation_.calibration()==&gain_; }
    const calibration::GainCalibration &gainCalibration() const { return gain_; }
    // The gain waits for the user (reference, review, retry): not an operation *OPC? waits for.
    bool gainAwaitsUser() const { return gainRunning() && gain_.waiting(); }
    // The zero or gain asked for last, also when refused (its result is then the refusal's).
    const calibration::ZeroProcedure *zeroRequested() const { return zeroRequested_; }
    bool isHardwareZero(const calibration::ZeroProcedure *p) const { return p==&hardwareZero_; }
    bool isGain(const calibration::ZeroProcedure *p) const { return p==&gain_; }
    // The calibration begun last (SYST:CAL:STAT?): a zero or gain (zeroOperation) or the interleave offset.
    enum class LastCalibration : uint8_t { None, Zero, Interleave };
    LastCalibration lastCalibration() const { return lastCalibration_; }
    uint32_t calibrationRuns() const { return calibrationRuns_; } // Begun, or refused by the zero itself.
    calibration::GainFile &gainFile() { return gainFile_; }
    // The user gain off (its values stay in the file); refused when the file was not read.
    bool factoryGain();
    // The cell cannot be saved without changing others (GainProfile::cellSavable): the saved profile
    // is off (Use factory gain) and holds other factors that saving would bring back.
    bool gainCellBlocked(unsigned channel,unsigned range) const {
        return gainFile_.loaded() && !gainFile_.values().cellSavable(channel,range);
    }
    // ChannelMatch (GitHub #80) on the user's own RUN records: Ok, or Busy (not Scope RUN, HOLD, a
    // calibration, Auto trials or a recording), Uncalibrated (no factory record, a channel without
    // scale), IoError (scope_gain.json unread), InvalidArgument (not both channels on at one V/div,
    // DC, or Roll). Both channels on: no interleave and no range boost, the physical range is the V/div.
    DataStatus gainMatchReady() const;
    // One measured cell into scope_gain.json, then in force for new records: every other cell as
    // saved. InvalidArgument: a factor out of bounds or gainCellBlocked; IoError: not read or not
    // written (the gain in force stays).
    DataStatus saveGain(unsigned channel,unsigned range,double factor);
    // The factory scale gain of a channel (record word / 100, the built-in 1.20 without a record), 0: none.
    double factoryScaleGain(unsigned channel) const {
        return scopeCalibration_.nominal() ? calibration::ScopeCalibration::NominalGain
             : calibration_.factoryScale(channel) ? calibration_.displayGain(channel) : 0;
    }
    // ZT706S service interleave offset (Unsupported elsewhere, Busy during calibration):
    // apply: in force for new records, not saved; save: the one in force to scope_interleave.json;
    // cancel: back to the saved one; reset: the factory record's, saved.
    DataStatus applyInterleave(float codes);
    DataStatus saveInterleave();
    DataStatus cancelInterleave();
    DataStatus resetInterleave();
    calibration::InterleaveFile &interleaveFile() { return interleaveFile_; }
    double gainInForce(unsigned channel,unsigned range) const { return scopeCalibration_.gain().factor(channel,range); }
    // The ZT706S offset in force and the saved profile. Each captured record keeps its own correction.
    float interleaveOffset() const { return scopeCalibration_.interleaveOffset(); }
    // No factory record: the Scope runs on the built-in defaults (ScopeCalibration::nominal), approximate.
    bool scopeNominal() const { return scopeCalibration_.nominal(); }
    const calibration::InterleaveProfile &savedInterleave() const { return interleaveFile_.values(); }
    // Interleave CH1 mode and the conditions that keep a request from interleaving.
    bool selectInterleave(bool on) { return selectInterleave(on ? scope::InterleaveMode::On : scope::InterleaveMode::Off); }
    bool selectInterleave(scope::InterleaveMode mode);
    bool interleaveSelected() const;
    uint32_t interleaveBlockers(const ScopeRequest &request) const;
    uint32_t interleaveBlockers() const { return interleaveBlockers(request_); }
    // Measure with grounded CH1 in Auto trigger while interleaving. The ZT706S saves a single
    // service offset, and the ZT703S saves one for the current timing.
    DataStatus beginInterleaveOffset(uint32_t now);
    void cancelInterleaveOffset();
    const calibration::InterleaveOffsetMeasurement &interleaveMeasurement() const { return interleaveMeasure_; }
    bool interleaveCalibrated() const;
    const float *interleaveOffsetAtClock() const; // The ZT703S offset measured at the clock that runs, or null.
#if OPENOSC_BOARD == 703
    // Outside a session each call reads the timer clock once. During one (interleaveMatchCalibrating)
    // it reads none: the clock captured at the start serves until a retime makes it InvalidArgument.
    // Reading RCC (SRD) while the DMA reads the ADC bus delays those reads (ISSUE33).
    DataStatus interleaveMatchReady() const;
    void interleaveMatchCalibrating(bool on);
    DataStatus saveInterleaveMatch(uint32_t coreHz, const Rational &rate, const scope::ChannelMetadata &channel,
                                   const scope::InterleaveMatch &filter);
#endif
#ifdef OPENOSC_INTERLEAVE_PROBE
    // Diagnostic probe (interleave_probe.hpp, env firmware_interleave_probe): the mode for new captures,
    // applied through an ordinary forced reconfigure (refused while held, during a calibration, an
    // AutoSetup or a recording); what blocks it for the request now; the mode a record was captured in.
    bool setInterleaveProbe(scope::ProbeMode mode);
    uint32_t interleaveProbeBlockers() const;
    const scope::InterleaveProbe &interleaveProbe() const { return probe_; }
#endif
    void cancelZero(uint32_t now);
    bool zeroBusy() const { return zeroOperation_.busy(); }
    const calibration::ZeroOperation &zeroOperation() const { return zeroOperation_; }
    calibration::ZeroFile &zeroFile() { return zeroFile_; }
    calibration::PwmFile &pwmFile() { return pwmFile_; }
    const calibration::ScopeCalibration &scopeCalibration() const { return scopeCalibration_; }
    // Every calibration file again (hardware zero, software zero, gain, interleave); the new
    // values apply to new captures.
    bool reloadCalibration();
    // Both zeros off (hardware first, then software); their values stay in the files.
    calibration::ZeroSelection::Result factoryZero();
    dmm::Session &meter() { return meter_; }
    board::GeneratorOutput &generator() { return generator_; }
    void referenceOutput(bool enabled) { referenceOutputEnabled_ = enabled; }
    // The ZT703S DAC stream shares the bus (Q-14, bus_load.cpp): while it runs (or announces its
    // start) the capture's maximum sample rate is halved (captureRateLimit). PWM and the ZT706S
    // module never load it. The one rule for the plans and for what the UI says about them.
    bool generatorLoadsBus() const;
    // The current compatibility profile. Parallel mode keeps it when only the screen changes.
    MeasurementMode measurementMode() const { return measurement_; }
    bool parallel() const { return parallel_; }
    bool setParallel(bool enabled, MeasurementMode view);
    bool scopeEnabled() const { return parallel_ || measurement_ == MeasurementMode::Oscilloscope; }
    bool meterEnabled() const { return parallel_ || measurement_ == MeasurementMode::Multimeter; }
    void poll(uint32_t nowMs);
    // What poll() does to the capture, generator, counter and UART streams, without FAT, UI or
    // LVGL: for the render idle hook while DMA2D draws (a frame's draw tasks hold their own
    // coordinates, so nothing they read changes).
    void serviceBackground(uint32_t nowMs);
    void beginShutdown();
    bool resume();
    // A core clock change (RunModeSwitch): every PLL1-timed user stops (capture TIM1/TIM3/TIM14 and
    // DMA, counters TIM2/TIM4/TIM5, generator TIM6/TIM13 and BDMA, DMM UART5, serial USART6), then
    // starts again from the new bus clocks. HOLD, a finished Single, the records, the requests and
    // the generator and serial settings stay; the Next plan (configuration_) follows the new clock.
    // Busy (nothing stopped) while a zero calibration, a record save, a DMM command or transfer, a
    // Roll snapshot copy, a retained record or a frame lease other than the HOLD one is in progress;
    // the background readout lease is given back, as for any change.
    ClockSuspend suspendClockUsers();
    // False when a user did not start again (its status says why); a capture waiting for the
    // memory of a frame still on show counts as started: poll starts it.
    bool resumeClockUsers();
    // The ZT706S module's OFF frame goes out first (bounded: ModuleLink::ExchangeMs). Ready also
    // when it was not acknowledged: power off, restart and Recovery do not hang on the module;
    // generatorOffConfirmed() says which, and the next boot sends OFF again.
    bool shutdownReady() const {
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
        if (bridgeOwned()) return false; // Power-off storage verification borrows Bank 1.
#endif
        return stopping_ && !dmmClosing_ && !recorder_.busy() && !logger_.active() && !session_.active() &&
               !generator_.busy();
    }
    bool generatorOffConfirmed() const { return generator_.offConfirmed(); }
    DataStatus status() const { return status_; }
    uint64_t nowUs() const { return timeUs_; }

  private:
    DataStatus zeroAvailable() const override;
    const ScopeRequest &zeroRequest() const override { return request_; }
    uint16_t zeroFactoryCrc() const override { return calibration_.crc(); }
    bool zeroHeld() const override { return scopeHeld_; }
    void zeroHold(bool hold) override { holdScopeCore(hold); }
    bool zeroStopGenerator() override;
    bool zeroConfigure(const ScopeRequest &request) override;
    bool zeroAppliedAt(uint32_t &at) const override;
    uint32_t zeroSequence() const override { return configuration_.sequence; }
    bool zeroAcquire(scope::FrameLease &frame) override { return store_.acquireLatest(frame); }
    void zeroRestoreFailed(const ScopeRequest &original) override;
    bool zeroRetain() override { return retainScope(); }
    bool zeroRestoreHeld(const ScopeRequest &original) override { return restoreHeld(original); }
    void zeroReleaseRetained() override { releaseRetained(); }
    bool restoreHeld(const ScopeRequest &request); // restoreHeldScope for its owner (AutoSetup or the zero).
    void serviceZero(uint32_t now);
    bool configureScopeCore(const ScopeRequest &request,bool force=false,bool preserveRecord=false);
    void describeChannels(scope::FrameMetadata &metadata);
    // The DMM control word follows what the generator's output needs (generator::controlBits).
    void followMeterGenerator();
    bool meterStarting() const; // Powered on (or about to be), no function reported yet.
    // The capture's share of the bus with the ZT703S DAC stream (bus_load.cpp, Q-14).
    bool dacStreamStarting() override;
    void followBusLoad();
    bool yieldBus();
    bool withinBusLimit() const;
    // StorageAdmission::Capture (storage_yield.cpp): a NOR SPI transfer is about to start. Captures
    // of at most SlowTransfers DMA transfers per second keep running through it.
    bool yieldForStorage() override;
    static constexpr double SlowTransfers = 10e6;
    // A capture above SlowTransfers DMA transfers per second (both the storage yield and the USB quiet).
    static bool fastTransfers(double pointsPerSecond, unsigned pointsPerTransfer) {
        return pointsPerSecond / pointsPerTransfer > SlowTransfers;
    }
    // The per-channel maximum at the running clock: its profile's ADC divider (RunMode), halved
    // while the DAC generator loads the bus.
    uint32_t captureRateLimit(bool interleaved = false) const;
    void holdScopeCore(bool hold);
    bool activate(MeasurementMode measurement);
    bool activateScope(); // The scope branch of activate: HOLD re-applied, otherwise a capture started.
    bool restartClockUsers(bool generator, bool measurement);
    bool startCapture();
    bool stopCapture(bool stopClock = false); // Also gives back the memory of an unpublished record.
    void releaseCaptureRegion();
    bool internalCapture() const;
    bool zeroTrial() const; // A zero calibration's trial phase: its captures alone are untriggered.
    bool reserveCapture(bool rolling, scope::CaptureBuffer &buffer);
    // Issues #89, #725: a change into a Normal or Single capture keeps the record on show for the
    // view (acquireShownScope), which projects it again while the capture waits. The record lies in one
    // slot and the next capture takes the other. It is from before the arm, so acquireScope, the trigger
    // inspection and hosts refuse it. A one-slot geometry (Compact, Split, 512K) has no room for it: the
    // store drops it, and the view moves the columns it has drawn (plot::Model::previewWindow).
    bool retainsShown(const ScopeRequest &next) const;
    // A record from before the arm of a Normal or Single capture (Auto takes any).
    bool beforeArm(uint32_t sequence) const {
        return request_.trigger.mode != scope::TriggerMode::Auto && int32_t(sequence - armSequence_) < 0;
    }
    bool samplePlan(scope::SamplePlan &plan) const;
    bool samplePlan(scope::SamplePlan &plan, const scope::CaptureBuffer &buffer, bool rolling) const;
    bool planCapture(scope::SamplePlan &plan, scope::CaptureBuffer &buffer, bool &rolling) const;
    // A timed video search uses the whole arena, while the requested budget still controls the record.
    static uint32_t recordBufferBudget(const ScopeRequest &request) {
        return request.trigger.videoSearchMs() ? scope::RecordBudget::Maximum : request.recordPoints;
    }
    uint32_t recordBufferBudget() const { return recordBufferBudget(request_); }
    scope::AcquisitionArena::Geometry recordGeometry(const ScopeRequest &request) const;
    scope::AcquisitionArena::Geometry recordGeometry() const { return recordGeometry(request_); }
    // ZT706S interleave (InterleavePolicy): whether a request gets it, the front end it then sets and
    // the frequency tracking for the range correction and gain (the HIGH ADC's correction:
    // interleaveOffset, public above).
    bool interleaving(const ScopeRequest &request) const;
    // The same policy and offset for a timer clock the caller has already read.
    uint32_t interleaveBlockers(const ScopeRequest &request, uint32_t timerHz) const;
    const float *interleaveOffsetAtClock(uint32_t timerHz) const;
    scope::FrontendSettings appliedFrontend(const ScopeRequest &request) const;
    scope::TriggerSettings triggerForFrame(const scope::FrameMetadata &metadata) const;
    void observeInterleave(const scope::FrameView &frame);
    bool describeNext(scope::FrameMetadata &metadata);
    void serviceScopeFrames(uint32_t now);
    void followTriggerWait(uint32_t now);
    void applyForce(); // forceScope() on the running capture, once it is one that can take it.
    // A record the trigger mode lets through: in Auto any, in Normal/Single a trigger or a forced capture.
    bool triggerAccepts(const scope::FrameMetadata &frame, bool found) const;
    void countTriggerEvent(bool accepted, const scope::FrameMetadata &frame); // scopeTriggerEvents.
    void serviceStreams(uint32_t now);
    bool startMeter();
    bool startMeterUart();
    // Private Detect can share the front end without exposing Parallel to SCPI.
    bool sharedMeterPower() const {
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
        return parallel_ || detectFromMeter();
#else
        return parallel_;
#endif
    }
    void applyMeterPower(bool enabled);
    void reportMeterStatus(DataStatus status) { if (!parallel_) status_ = status; }
    // The calibration reference follows the user's setting and the Scope's current operating state.
    bool referenceAllowed() const;
    bool referenceOutputEnabled_ = true;
    void serviceScopeCapture(uint32_t now);
    static constexpr uint32_t ConfigQuietMs = 20;
    static constexpr double FullRateSamples = 100e6;
    bool capturePaused_ = false;
    static constexpr uint32_t FrameDemandMs = 500;
    uint32_t frameRequestedAt_ = 0xffff0000U;
    uint32_t configuredAt_ = 0xffff0000U; // Far from boot time: the first change is never a burst.
    bool findTrigger(const scope::FrameView &frame,uint32_t &index);
    void serviceRolling(uint32_t now);
    bool validateScope(const ScopeRequest &request) const;
    bool requestDmmKey(dmm::KeyCommand::Action action);
    // Shutdown with a stroke still owed (beginShutdown): its 21 goes before the UART stops, within
    // DmmCloseMs; past that, or a UART fault, the commands are abandoned and the UART stops all the same.
    void serviceDmmClose(uint32_t now);
    void stopDmmUart();
    // Both a mode change and leaving parallel operation can turn off the meter under Scope.
    bool needsExitToVoltage() const;
    void beginExitToVoltage();
    void serviceExitToVoltage(uint32_t now);
    void finishExitToVoltage(uint32_t now);
    dmm::ExitToVoltage exitToVoltage_;
    void serviceDmmWatchdog(uint32_t now);
    void restartDmmUart();
    static_assert(dmm::LinkWatchdog::OffMs <= dmm::FunctionSelector::PowerOnWaitMs, "A selection's deadline covers the power-on wait");
    dmm::LinkWatchdog watchdog_; // Silence power-cycles, the minimum off time, the UART's bounded restarts.
    static constexpr uint32_t DmmCloseMs = 500;
    bool dmmClosing_ = false;
    uint32_t dmmCloseDeadline_ = 0;
    PeripheralResources resources_;
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
    PeripheralLease bridgeLease_;
    usb::UartBridge bridge_;
    bool bridgeStopping_ = false, detectOwned_ = false;
    bool bridgeScopeOverride_ = false; // Held until RX DMA has stopped, including retries.
    bool detectFromMeter() const { return detectOwned_ && beforeBridgeMode_==MeasurementMode::Multimeter; }
    bool beginBridgeCapture(bool listening);
    void collectDetect();
    ScopeRequest beforeBridge_;
    MeasurementMode beforeBridgeMode_ = MeasurementMode::Oscilloscope;
    bool startUartCapture(unsigned baud = 115200, uint8_t frame = 0);
    bool setUartReceive(bool start);
#endif
    // Puts a changed calibration in force: a running capture restarts at once (both caches see the
    // offsets' generation; the description takes gain and interleave); in HOLD the next RUN does.
    void calibrationChanged();
    bool calibrate(uint32_t now,calibration::ZeroProcedure &procedure);
    DataStatus interleaveChange() const;
    CalibrationData calibration_; // The factory record: read-only.
    FactoryRecordPolicy factoryRecordPolicy_ = FactoryRecordPolicy::Auto; // The one this boot read the record with.
    calibration::ScopeCalibration scopeCalibration_{calibration_};
    calibration::ZeroFile zeroFile_;
    calibration::PwmFile pwmFile_;
    calibration::ZeroCalibration softwareZero_{zeroFile_,scopeCalibration_};
    calibration::PwmZeroCalibration hardwareZero_{scopeCalibration_,pwmFile_};
    calibration::GainFile gainFile_;
    calibration::InterleaveFile interleaveFile_;
#if OPENOSC_BOARD == 703
    calibration::InterleaveMatchProfiles interleaveMatchProfiles_;
    // The timer clock captured when the session started, zero outside one, and the retime count then.
    uint32_t matchTimerHz_ = 0, matchClockChanges_ = 0;
    const scope::InterleaveMatch *matchFor(const scope::FrameMetadata &metadata,
                                          const scope::FrontendSettings &frontend, const Rational &rate) const;
#endif
    calibration::GainCalibration gain_{scopeCalibration_,gainFile_};
    calibration::ZeroOperation zeroOperation_;
    uint32_t frontendGeneration_=0; // Of the offsets the running capture was configured with.
    bool zeroBlocked_=false;
    uint32_t zeroMinimumSequence_=0;
    scope::AnalogFrontend frontend_;
    uint32_t zeroApplies_=0; // frontend_.applies() before the zero's last configure.
    scope::CaptureDma capture_;
    scope::AcquisitionArena arena_;
    scope::FrameStore store_{resources_, arena_};
    scope::PulseCounters counters_;
    scope::RollingBuffer rolling_{scope::AcquisitionArena::rollHistory(),scope::AcquisitionArena::RollWindow};
    uint8_t captureRegion_ = 0, retainedRegion_ = 0;
    scope::FrameView retained_;
    scope::FrameLease inspected_; // DataAccess's own look at a new frame, until the end of poll.
    bool trials_ = false, holdPending_ = false, captureWaiting_ = false;
    bool forcePending_ = false;   // forceScope() not yet taken by a capture that can complete it.
    // stageScope() changed the request after the running (or last) capture started: that capture's
    // record is the old plan, so leaving HOLD restarts instead of keeping it (Root HIL 2026-11-13).
    bool staged_ = false;
    uint32_t forcedSequence_ = 0; // The capture forced last, until its record is adopted (0: none).
    uint32_t acceptedSequence_ = 0; // scopeFrameSequence().
    uint32_t triggerEvents_ = 0;    // scopeTriggerEvents().
    // The newest capture sequence that cannot step it: the last counted, or the last started at an
    // arm (its record is from before; restartTriggerEvents).
    uint32_t triggerFloor_ = 0;
    void restartTriggerEvents() { triggerFloor_ = sequence_; capture_.restartHoldoff(); } // Its first trigger is not held off.
    // The trigger's holdoff outlasts the next capture's own needs: the only record memory keeps the
    // shown record until then, so HOLD has it. A force waits for nothing.
    bool holdoffKeepsShown();
    double recordMs() const; // Of the record the last capture was planned for.
    static constexpr uint32_t HoldoffLeadMs = 100; // The start, the settling and a busy main loop.
    uint32_t acceptedAt_ = 0;       // When it was accepted (FrameHosts::HoldMs).
    FrameHosts frameHosts_;
    bool hostOwed(uint32_t now) const; // The record on show is accepted and still owed to a USB host.
    uint32_t holdDeadline_ = 0;
    static constexpr uint32_t HoldWaitMs = 2000;
    dmm::UartDma uart_;
    bool parallel_ = false;
    board::GeneratorOutput generator_;
    board::DmmSerialOutput serial_;
    bool clockSuspended_ = false, generatorRetime_ = false, serialRetime_ = false;
    uint16_t meterGeneratorBits_ = 0; // generator::controlBits in the DMM word now.
    // busLoad_: the bus load the plans follow; busAnnounced_: a DAC stream starts right now.
    bool busLoad_ = false, busAnnounced_ = false;
    dmm::PacketFramer framer_;
    dmm::Session meter_;
    dmm::MeterCommands dmm_; // Every DMM command on uart_ (selector, keys, range, the AUTO/RANGE stroke).
    ScopeRecorder recorder_;
    DmmCsvLogger logger_;
#ifdef OPENOSC_APPLICATION
    DmmSessionRecorder &session_; // ITCM (dmmSessionRecorder): not in main()'s frame.
#else
    DmmSessionRecorder session_;
#endif
    dmm::Function meterFunction() const; // The logs' function of a reading (thermocouple: Temperature, current clamp: DC or AC current).
    dmm::ThermocoupleType thermocoupleType() const; // The curve of a thermocouple reading; Count otherwise (an RTD too).
    dmm::TemperatureSensor temperatureSensor() const; // The sensor of a temperature reading; Thermocouple otherwise.
    void serviceTemperatureSensor();
    scope::FrameLease heldFrame_;
    scope::HeldTrigger heldTrigger_;
    scope::InterleaveTracker interleave_; // ZT706S: CH1's frequency, range correction and gain (InterleaveTracker).
    bool interleaveHeadroom_ = false; // ZT703S: a higher physical range after sustained clipping.
    scope::InterleaveConditions::Inputs interleaveInputs(const ScopeRequest &request, uint32_t timerHz) const;
    float recordInterleaveOffset() const;
    // The ZT706S factory interleave and its curves (range correction, display gain); never the ZT703S's.
    static constexpr bool factoryInterleave() { return board::Current::Features.adcInterleave; }
    scope::InterleaveMode interleaveMode_ = factoryInterleave() ? scope::InterleaveMode::Auto : scope::InterleaveMode::Off;
    calibration::InterleaveOffsetMeasurement interleaveMeasure_;
    bool interleaveRestart_ = false;
    LastCalibration lastCalibration_ = LastCalibration::None;
    uint32_t calibrationRuns_ = 0;
    const calibration::ZeroProcedure *zeroRequested_ = nullptr;
    uint32_t interleaveGeneration_ = 0; // The front-end offsets' generation a running measurement began under.
    void serviceInterleaveOffset(uint32_t now);
    void finishInterleaveOffset();
    void endInterleaveOffset(calibration::InterleaveOffsetMeasurement::Result result);
    // Whether a running offset measurement still measures what it began on, were `request` captured now.
    bool interleaveMeasureHolds(const ScopeRequest &request) const;
    bool saveInterleaveProfile(const calibration::InterleaveProfile &profile); // The file (zero_calibration.cpp).
#ifdef OPENOSC_INTERLEAVE_PROBE
    scope::InterleaveProbe probe_;
    scope::InterleaveProbe::Inputs probeInputs(const ScopeRequest &request) const;
#endif
    ScopeRequest request_;
    scope::FrameMetadata configuration_;
    uint64_t rollingConsumed_=0,rollingPublished_=0;
    uint32_t rollingAt_=0;
    bool rollingActive_=false,rollingLost_=false;
    scope::TriggerCache triggerCache_;
    scope::FrameLease readout_;
    uint32_t readoutRevision_ = 0;
    scope::BackgroundReader *background_ = nullptr; // The decoder's job (ITCM); its lease is its own.
    void revokeBackground() { releaseReadout(); if (background_) background_->revoke(); }
    MeasurementMode measurement_ = MeasurementMode::Oscilloscope;
    DataStatus status_ = DataStatus::NoData;
    uint32_t holdReleases_ = 0;
    // A capture fault (HardwareError, Timeout, Overflow) is owed a restart until a start succeeds: HOLD
    // waits for that restart (holdScopeCore) also in the pass its retry came due but could not start.
    bool captureRestartOwed_ = false;
    bool initialized_ = false, active_ = false, stopping_ = false, scopeHeld_ = false, singleDone_ = false, captureFailed_ = false,
         recordPending_ = false;
    dmm::SensorSwitch sensorSwitch_;
    ScopeRecorder::Format recordFormat_ = ScopeRecorder::Format::Raw;
    uint32_t sequence_ = 0, previousTick_ = 0, receiveErrors_ = 0, receiveOverflows_ = 0;
    uint64_t timeUs_ = 0;
    uint32_t armSequence_ = 0, captureRetryAt_ = 0;
    static constexpr uint32_t CaptureRetryMs = 50;
    bool triggerWaiting_ = false, acceptedTriggered_ = false; // acceptedTriggered_: TRIG:STAT? TD.
    uint64_t dmmActivatedAtUs_ = 0, recordDeadlineUs_ = 0;
    DataStatus recordStatus_ = DataStatus::NoData;
    // followTriggerWait: since when (armedAt_) the capture armedSequence_ has been seen Armed.
    static constexpr uint32_t TriggerWaitMs = 250;
    uint32_t armedSequence_ = 0, armedAt_ = 0;
    bool armedSeen_ = false;
    // A qualified trigger's unqualified candidates rearm a new capture each (CaptureDma::misses): Armed
    // never lasts, so WAIT follows TriggerWaitMs of them without an accepted record.
    uint32_t missesSeen_ = 0;
#ifdef OPENOSC_GD32H737
    bool screenshotPaused_ = false;
#endif
    bool usbQuiet_ = false; // quietCapture(true): no fast capture starts.
};
} // namespace openosc
