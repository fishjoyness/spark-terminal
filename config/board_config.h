#pragma once

namespace spark::board {

inline constexpr char kBoardName[] = "YD-ESP32-23";
inline constexpr char kPcbRevision[] = "2022-V1.3";
inline constexpr char kModule[] = "ESP32-S3-N16R8";

// The checked-in target is still the bench-tested 2022-V1.3 board. Keep V1.1
// battery I/O disabled here so GPIO2 on an old board cannot trigger a false
// low-voltage shutdown. Set true only in the verified V1.1 board profile.
inline constexpr bool kBatteryManagementEnabled = false;
inline constexpr bool kPgoodHardwareConfirmed = false;
inline constexpr bool kLedFullActiveHigh = true;

// Peripheral assignments live in pins.h. LCD wiring is BENCH TESTED; later
// peripherals remain gated by their own hardware stages.

}  // namespace spark::board
