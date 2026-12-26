#pragma once
#include "openosc/instrument/mode.hpp"

namespace openosc {
// MODE tap: alternate Scope and DMM. From the generator, return to Scope.
constexpr MeasurementMode nextMode(MeasurementMode mode) {
    return mode == MeasurementMode::Oscilloscope ? MeasurementMode::Multimeter : MeasurementMode::Oscilloscope;
}
// MODE hold: open the generator from Scope or DMM. From the generator, open DMM.
constexpr MeasurementMode heldMode(MeasurementMode mode) {
    return mode == MeasurementMode::Generator ? MeasurementMode::Multimeter : MeasurementMode::Generator;
}
#if OPENOSC_BOARD == 703 && !defined(OPENOSC_GD32H737)
// The fourth screen is transient. It never indexes per-instrument arrays.
constexpr bool opensBridge(MeasurementMode current, bool enabled) {
    return enabled && current == MeasurementMode::Generator;
}
constexpr MeasurementMode tapMode(MeasurementMode current, bool enabled) {
    return enabled && current == MeasurementMode::Multimeter ? MeasurementMode::Generator : nextMode(current);
}
#endif
} // namespace openosc
