#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "app/app_state.h"
#include "app/deep_sleep_model.h"
#include "app/focus_outbox_model.h"
#include "power/battery_model.h"
#include "app/local_clock.h"
#include "app/voice_text_fixture.h"
#include "app/voice_capture_metrics.h"
#include "app/voice_recording_limits.h"
#include "app/terminal_sync_model.h"
#include "app/weekly_stats.h"
#include "audio/pcm_stats.h"
#include "audio/pcm_gain.h"
#include "audio/voice_volume.h"
#include "app/brightness.h"
#include "network/device_voice_contract.h"
#include "network/bounded_http_capture.h"
#include "network/bootstrap_request_latch.h"
#include "network/wav_upload_progress.h"
#include "input/debounced_press_latch.h"
#include "app/voice_button_priority.h"
#include "ui/font.h"
#include "ui/schedule_layout.h"
#include "ui/screens/common.h"
#include "ui/screens/screens.h"
#include "ui/text_viewport.h"
#include "ui/ui_theme.h"
#include "ui/voice_animation.h"
#include "ui/weekly_summary.h"

namespace {

void expect(bool condition, const char* message);

void test_bounded_http_capture_and_bootstrap_coalescing()
{
    using namespace spark::network;

    std::array<char, 8> storage{};
    BoundedHttpCapture capture = make_bounded_http_capture(storage.data(), storage.size());
    expect(append_bounded_http_data(capture, "abc", 3U) &&
               append_bounded_http_data(capture, "defg", 4U) &&
               capture.length == 7U && std::strcmp(storage.data(), "abcdefg") == 0,
           "bounded HTTP capture accepts chunked payload up to its documented limit");
    expect(!append_bounded_http_data(capture, "x", 1U) &&
               capture.error == HttpCaptureError::kResponseTooLarge &&
               capture.length == 7U && std::strcmp(storage.data(), "abcdefg") == 0,
           "oversized HTTP response fails without growing or corrupting the buffer");

    BoundedHttpCapture unavailable = make_bounded_http_capture(nullptr, 4096U);
    expect(unavailable.error == HttpCaptureError::kAllocationFailed &&
               !append_bounded_http_data(unavailable, "data", 4U),
           "HTTP response allocation failure is represented as a normal capture error");

    BootstrapRequestLatch latch;
    expect(latch.request() && !latch.request() && latch.pending(),
           "repeated bootstrap requests coalesce while one request is pending");
    expect(latch.take() && latch.running() && !latch.take() && !latch.request(),
           "only one coalesced bootstrap request can enter the running state");
    latch.complete();
    expect(!latch.running() && latch.request(),
           "a later explicit bootstrap request is accepted after completion");
}

void test_voice_green_priority_and_upload_progress()
{
    using spark::app::VoiceButtonPriorityAction;
    using spark::app::voice_button_priority_action;
    using spark::input::DebouncedPressLatch;
    using spark::network::AsyncHttpDisposition;
    using spark::network::AsyncUploadDeadline;
    using spark::network::WavUploadProgress;
    using spark::network::WavUploadStage;
    using spark::network::classify_async_http_result;

    DebouncedPressLatch latch(3U);
    latch.reset(false, 0U);
    latch.observe(true, 10U);
    latch.observe(false, 12U);
    expect(!latch.take(false, 20U), "GREEN bounce shorter than debounce never submits");

    latch.observe(true, 30U);
    expect(!latch.take(true, 32U) && latch.take(true, 33U) && !latch.take(true, 40U),
           "GREEN held press submits once after debounce while still down");
    latch.observe(false, 50U);
    expect(!latch.take(false, 60U), "GREEN release cannot duplicate priority submit");

    latch.observe(true, 70U);
    latch.observe(false, 75U);
    expect(latch.take(false, 100U) && !latch.take(false, 101U),
           "GREEN press fully hidden by LCD blocking is latched and consumed once");
    latch.observe(true, 110U);
    expect(latch.take(true, 113U), "GREEN can submit again after a complete release");
    latch.suppress_current_gesture();
    expect(!latch.take(true, 120U), "consume-until-release suppresses repeated held trigger");

    expect(voice_button_priority_action(true, true, false) ==
               VoiceButtonPriorityAction::kSubmit,
           "LISTENING debounced GREEN press selects submit");
    expect(voice_button_priority_action(true, true, true) ==
               VoiceButtonPriorityAction::kCancel,
           "simultaneous LISTENING RED and GREEN deterministically selects RED cancel");
    expect(voice_button_priority_action(false, true, false) ==
               VoiceButtonPriorityAction::kNone,
           "priority GREEN is voice-only and cannot alter other pages");

    constexpr std::size_t short_pcm_bytes = 32000U;
    WavUploadProgress upload(44U + short_pcm_bytes);
    upload.set_stage(WavUploadStage::kHeader);
    upload.record_written(44U);
    upload.set_stage(WavUploadStage::kPcm);
    for (std::size_t sent = 0U; sent < short_pcm_bytes;) {
        const std::size_t chunk = std::min<std::size_t>(4096U, short_pcm_bytes - sent);
        upload.record_written(chunk);
        sent += chunk;
    }
    expect(upload.complete() && upload.sent_bytes() == 32044U,
           "short WAV upload accounts for header plus every partial/final PCM chunk");

    WavUploadProgress failed(1440044U);
    failed.set_stage(WavUploadStage::kHeader);
    failed.record_written(44U);
    failed.set_stage(WavUploadStage::kPcm);
    failed.record_written(4096U);
    failed.record_failure(4096U, -1);
    expect(!failed.complete() && failed.sent_bytes() == 4140U &&
               failed.failed_requested_bytes() == 4096U && failed.write_return() == -1 &&
               failed.stage() == WavUploadStage::kPcm,
            "failed WAV upload preserves exact stage, byte offset, request and write return");

    constexpr int perform_ok = 0;
    constexpr int perform_eagain = 7;
    constexpr int perform_failure = -99;
    constexpr int tls_want_write = -0x6880;
    constexpr int async_backpressure = -0x7007;
    expect(classify_async_http_result(perform_ok, perform_ok, perform_eagain) ==
               AsyncHttpDisposition::kComplete &&
               classify_async_http_result(perform_eagain, perform_ok, perform_eagain) ==
                AsyncHttpDisposition::kRetry &&
               classify_async_http_result(tls_want_write, perform_ok, perform_eagain) ==
                AsyncHttpDisposition::kFailure &&
               classify_async_http_result(perform_failure, perform_ok, perform_eagain) ==
                AsyncHttpDisposition::kFailure,
            "async HTTP retries only supported EAGAIN and rejects raw TLS WANT_WRITE");

    enum class SimStatus { kComplete, kFailure, kCancelled, kDeadline };
    struct SimResult {
        SimStatus status = SimStatus::kFailure;
        std::vector<std::uint8_t> received;
        std::size_t attempts = 0U;
        std::size_t retries = 0U;
    };
    const auto simulate_async_upload = [=](
        const std::vector<std::uint8_t>& body,
        const std::vector<int>& script,
        std::size_t cancel_before_attempt,
        std::uint64_t deadline_ms) {
        SimResult result;
        AsyncUploadDeadline deadline(0U, deadline_ms);
        std::size_t cursor = 0U;
        std::uint64_t now_ms = 0U;
        while (true) {
            if (result.attempts == cancel_before_attempt) {
                result.status = SimStatus::kCancelled;
                return result;
            }
            if (deadline.expired(now_ms)) {
                result.status = SimStatus::kDeadline;
                return result;
            }

            const int scripted = result.attempts < script.size()
                ? script[result.attempts]
                : static_cast<int>(std::min<std::size_t>(4096U, body.size() - cursor));
            ++result.attempts;
            int perform_result = perform_eagain;
            if (scripted == async_backpressure) {
                perform_result = perform_eagain;
            } else if (scripted < 0) {
                perform_result = perform_failure;
            } else if (scripted > 0) {
                const std::size_t written = std::min<std::size_t>(
                    static_cast<std::size_t>(scripted), body.size() - cursor);
                result.received.insert(
                    result.received.end(), body.begin() + cursor, body.begin() + cursor + written);
                cursor += written;
                if (cursor == body.size()) perform_result = perform_ok;
            }

            const AsyncHttpDisposition disposition = classify_async_http_result(
                perform_result, perform_ok, perform_eagain);
            if (disposition == AsyncHttpDisposition::kComplete) {
                result.status = SimStatus::kComplete;
                return result;
            }
            if (disposition == AsyncHttpDisposition::kFailure) {
                result.status = SimStatus::kFailure;
                return result;
            }
            ++result.retries;
            now_ms += 10U;
        }
    };

    std::vector<std::uint8_t> wav(44U + 3U * 4096U + 777U);
    for (std::size_t i = 0; i < wav.size(); ++i) {
        wav[i] = static_cast<std::uint8_t>((i * 37U + 11U) & 0xffU);
    }
    const std::size_t never_cancel = static_cast<std::size_t>(-1);
    const SimResult normal = simulate_async_upload(wav, {}, never_cancel, 1000U);
    expect(normal.status == SimStatus::kComplete && normal.received == wav,
           "normal async upload delivers the exact WAV byte stream");

    const SimResult third_chunk_raw_want = simulate_async_upload(
        wav, {44, 4096, 4096, tls_want_write}, never_cancel, 1000U);
    expect(third_chunk_raw_want.status == SimStatus::kFailure &&
               third_chunk_raw_want.retries == 3U &&
               third_chunk_raw_want.received.size() == 44U + 2U * 4096U &&
               std::equal(
                   third_chunk_raw_want.received.begin(),
                   third_chunk_raw_want.received.end(),
                   wav.begin()),
            "raw TLS WANT_WRITE on the third PCM chunk terminates without replay");

    const SimResult third_chunk_backpressure = simulate_async_upload(
        wav, {44, 4096, 4096, async_backpressure}, never_cancel, 1000U);
    expect(third_chunk_backpressure.status == SimStatus::kComplete &&
               third_chunk_backpressure.retries >= 1U &&
               third_chunk_backpressure.received == wav,
            "official async EAGAIN resumes internal progress without duplicate bytes");

    const SimResult partial_then_unknown = simulate_async_upload(
        wav, {44, 4096, 512, -1}, never_cancel, 1000U);
    expect(partial_then_unknown.status == SimStatus::kFailure &&
               partial_then_unknown.received.size() == 44U + 4096U + 512U &&
               std::equal(
                   partial_then_unknown.received.begin(),
                   partial_then_unknown.received.end(),
                   wav.begin()),
           "unknown progress after a permanent error terminates without replaying bytes");

    const SimResult deadline_backpressure = simulate_async_upload(
        wav,
        {async_backpressure, async_backpressure, async_backpressure,
         async_backpressure, async_backpressure, async_backpressure},
        never_cancel,
        30U);
    expect(deadline_backpressure.status == SimStatus::kDeadline &&
               deadline_backpressure.attempts == 3U &&
               deadline_backpressure.received.empty(),
           "continuous async backpressure stops at the absolute deadline");

    const SimResult cancelled_upload = simulate_async_upload(
        wav, {44, 4096, 4096}, 2U, 1000U);
    expect(cancelled_upload.status == SimStatus::kCancelled &&
               cancelled_upload.received.size() == 44U + 4096U,
           "upload cancellation is observed between bounded async polls");

    const SimResult failed_request = simulate_async_upload(
        wav, {-1}, never_cancel, 1000U);
    const SimResult retry_request = simulate_async_upload(wav, {}, never_cancel, 1000U);
    expect(failed_request.status == SimStatus::kFailure &&
               retry_request.status == SimStatus::kComplete &&
               retry_request.received == wav,
           "a failed request does not poison a fresh upload state machine");
}

void test_deep_sleep_timer_alarm_and_record_contract()
{
    using namespace spark::app;
    constexpr std::int64_t now = 2000000000LL;

    const auto running_plan = [now](std::uint32_t remaining) {
        DeepSleepPlanInput input{};
        input.now_utc = now;
        input.timer_running = true;
        input.timer_remaining_seconds = remaining;
        input.timer_duration_minutes = static_cast<std::uint16_t>(remaining / 60U);
        return make_deep_sleep_plan(input);
    };
    expect(running_plan(60U * 60U).allowed &&
               running_plan(60U * 60U).selected_sleep_seconds == 50U * 60U,
           "60-minute Timer sleeps until the ten-minute prewake boundary");
    expect(running_plan(30U * 60U).allowed &&
               running_plan(30U * 60U).selected_sleep_seconds == 20U * 60U,
           "30-minute Timer sleeps for twenty minutes");
    expect(running_plan(15U * 60U).allowed &&
               running_plan(15U * 60U).selected_sleep_seconds == 5U * 60U,
           "15-minute Timer sleeps for five minutes");
    expect(!running_plan(10U * 60U).allowed &&
               running_plan(10U * 60U).reject_reason ==
                   DeepSleepRejectReason::kTimerTooClose,
           "ten-minute Timer does not enter Deep Sleep");
    expect(!running_plan(8U * 60U).allowed,
           "eight-minute Timer does not enter Deep Sleep");

    DeepSleepPlanInput sixty{};
    sixty.now_utc = now;
    sixty.timer_running = true;
    sixty.timer_remaining_seconds = 60U * 60U;
    sixty.timer_duration_minutes = 60U;
    const DeepSleepPlan sixty_plan = make_deep_sleep_plan(sixty);
    DeepSleepRecord sixty_record = make_deep_sleep_record(sixty, sixty_plan);
    expect(deep_sleep_record_valid(sixty_record),
           "running Timer creates a checksum-valid RTC sleep record");
    const TimerSleepRestore early = restore_timer_from_deep_sleep_record(
        sixty_record, true, now + 20LL * 60LL);
    expect(early.state == TimerSleepRestoreState::kRunning &&
               early.remaining_seconds == 40U * 60U,
           "RED early wake restores about forty minutes, not sixty or ten");
    const TimerSleepRestore prewake = restore_timer_from_deep_sleep_record(
        sixty_record, true, now + 50LL * 60LL);
    expect(prewake.state == TimerSleepRestoreState::kRunning &&
               prewake.remaining_seconds == 10U * 60U,
           "scheduled wake restores the ten-minute Timer remainder");
    const TimerSleepRestore late = restore_timer_from_deep_sleep_record(
        sixty_record, true, now + 61LL * 60LL);
    expect(late.state == TimerSleepRestoreState::kRinging &&
               late.remaining_seconds == 0U,
           "wake after the absolute Timer deadline restores directly to RINGING");

    DeepSleepPlanInput paused{};
    paused.now_utc = now;
    paused.timer_paused = true;
    paused.timer_remaining_seconds = 1117U;
    paused.timer_duration_minutes = 30U;
    const DeepSleepPlan paused_plan = make_deep_sleep_plan(paused);
    expect(paused_plan.allowed && paused_plan.timer_wake_utc == 0 &&
               paused_plan.selected_wake_utc == 0,
           "paused Timer permits RED-only Deep Sleep without Timer RTC wake");
    const DeepSleepRecord paused_record = make_deep_sleep_record(paused, paused_plan);
    const TimerSleepRestore paused_restore = restore_timer_from_deep_sleep_record(
        paused_record, true, now + 3600LL);
    expect(paused_restore.state == TimerSleepRestoreState::kPaused &&
               paused_restore.remaining_seconds == 1117U,
           "paused Timer remains paused with unchanged remaining time");

    DeepSleepPlanInput ringing{};
    ringing.now_utc = now;
    ringing.timer_ringing = true;
    const DeepSleepPlan ringing_plan = make_deep_sleep_plan(ringing);
    expect(!ringing_plan.allowed &&
               ringing_plan.reject_reason == DeepSleepRejectReason::kTimerRinging,
           "ringing Timer blocks Deep Sleep");

    DeepSleepPlanInput combined{};
    combined.now_utc = now;
    combined.timer_running = true;
    combined.timer_remaining_seconds = 40U * 60U;
    combined.timer_duration_minutes = 40U;
    combined.has_future_alarm = true;
    combined.alarm_seconds_until = 20U * 60U;
    combined.alarm_deep_sleep_enabled = true;
    const DeepSleepPlan combined_plan = make_deep_sleep_plan(combined);
    expect(combined_plan.allowed &&
               combined_plan.timer_wake_utc == now + 30LL * 60LL &&
               combined_plan.alarm_wake_utc == now + 20LL * 60LL - 30LL &&
               combined_plan.selected_wake_utc == combined_plan.alarm_wake_utc,
           "Timer plus Alarm selects the earlier Alarm prewake");
    combined.alarm_deep_sleep_enabled = false;
    expect(make_deep_sleep_plan(combined).reject_reason ==
               DeepSleepRejectReason::kAlarmWakeUnverified,
           "production Alarm feature flag rejects sleep while an Alarm exists");

    expect(restore_timer_from_deep_sleep_record(
               sixty_record, false, now + 20LL * 60LL).state ==
               TimerSleepRestoreState::kNone,
           "ordinary POWERON never restores an old Timer sleep record");
    DeepSleepRecord corrupted = sixty_record;
    corrupted.remaining_seconds_at_sleep += 1U;
    expect(!deep_sleep_record_valid(corrupted) &&
               restore_timer_from_deep_sleep_record(
                   corrupted, true, now + 60LL).state == TimerSleepRestoreState::kNone,
           "checksum-invalid record is discarded without a fake Timer");
    consume_deep_sleep_record(sixty_record);
    expect(!deep_sleep_record_valid(sixty_record) &&
               restore_timer_from_deep_sleep_record(
                   sixty_record, true, now + 60LL).state == TimerSleepRestoreState::kNone,
           "consumed record cannot restore the Timer a second time");

    AppState restored_timer;
    expect(restored_timer.restore_timer_running_from_sleep(60U, 2400U, 1000000LL) &&
               restored_timer.timer_remaining_seconds(1000000LL) == 2400U &&
               restored_timer.timer_remaining_seconds(11000000LL) == 2390U,
           "TimerModel restoration resumes from restored remaining seconds");

    AppState focus;
    focus.show_home();
    expect(focus.restore_active_focus("math_practice", 1200U, 1000000LL) &&
               focus.running() && focus.elapsed_seconds(11000000LL) == 1210U,
           "Backend currentFocus restoration keeps elapsed sleep time in Focus");
}

void test_focus_outbox_offline_restart_and_idempotency_contract()
{
    using namespace spark::app;
    FocusOutboxData outbox{};
    seal_focus_outbox(outbox);
    expect(focus_outbox_valid(outbox), "empty Focus outbox is checksummed");

    FocusOutboxRecord record{};
    std::strcpy(record.record_id, "11111111-2222-4333-8444-555555555555");
    std::strcpy(record.subject_code, "math");
    std::strcpy(record.activity_code, "math_practice");
    std::strcpy(record.started_at, "2026-10-12T10:00:00+08:00");
    record.start_sequence = 0U;
    expect(focus_outbox_append(outbox, record), "offline START is durably modelled");
    expect(outbox.records[0].start_sequence == 0U,
           "first durable device sequence may validly start at zero");

    std::size_t index = 99U;
    expect(focus_outbox_next_action(outbox, index) == FocusSyncAction::kStart && index == 0U,
           "START is always uploaded before COMPLETE");
    expect(focus_outbox_checkpoint(outbox, record.record_id, 600U),
           "running Focus stores a coarse confirmed checkpoint");

    FocusOutboxData after_power_loss = outbox;
    expect(focus_outbox_valid(after_power_loss) &&
               focus_outbox_running(after_power_loss) != nullptr &&
               focus_outbox_running(after_power_loss)->checkpoint_seconds == 600U,
           "RUNNING Focus survives simulated restart without counting outage time");

    expect(focus_outbox_acknowledge_start(
               after_power_loss, record.record_id, 91U, 0),
           "server START acknowledgement is persisted");
    std::strcpy(record.complete_request_id, "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee");
    expect(focus_outbox_complete(
               after_power_loss, record.record_id, record.complete_request_id, 101U,
               "2026-10-12T10:40:00+08:00", 2400U),
           "40 minute COMPLETE is persisted while offline");
    expect(focus_outbox_next_action(after_power_loss, index) == FocusSyncAction::kComplete,
           "acknowledged START advances to exactly one COMPLETE");

    FocusOutboxData retry_after_lost_ack = after_power_loss;
    expect(focus_outbox_next_action(retry_after_lost_ack, index) == FocusSyncAction::kComplete &&
               std::strcmp(retry_after_lost_ack.records[index].complete_request_id,
                           record.complete_request_id) == 0 &&
               retry_after_lost_ack.records[index].complete_sequence == 101U,
           "lost server response retries the same COMPLETE id and sequence");
    expect(focus_outbox_remove(retry_after_lost_ack, record.record_id) &&
               retry_after_lost_ack.count == 0U,
           "server confirmation safely clears the synchronized record");
}

void test_battery_management_model()
{
    using namespace spark::power;
    std::uint32_t samples[kBatterySampleCount]{};
    for (std::size_t index = 0U; index < kBatterySampleCount; ++index) {
        samples[index] = 1900U;
    }
    samples[0] = 200U;
    samples[15] = 3200U;
    expect(filtered_pin_millivolts(samples, kBatterySampleCount) == 1900U,
           "16-sample trimmed filter rejects ADC outliers");
    expect(battery_millivolts_from_pin(1900U) == 3800U,
           "100k+100k divider uses an exact x2 conversion");
    expect(estimate_battery_percent(3800U) == 60U,
           "battery percentage is a labelled voltage-curve estimate");

    BatteryInputs unknown_power{};
    unknown_power.adc_pin_millivolts = 2100U;
    unknown_power.charge_signal_valid = true;
    const BatterySnapshot uncertain = evaluate_battery(unknown_power);
    expect(uncertain.charge_state == BatteryChargeState::kUnknown && !uncertain.full_led,
           "CHG_N high without confirmed PGOOD never reports FULL");

    BatteryInputs charging = unknown_power;
    charging.charging_active_low = true;
    expect(evaluate_battery(charging).charge_state == BatteryChargeState::kCharging,
           "CHG_N low reports charging without claiming full");

    BatteryInputs full = unknown_power;
    full.external_power_signal_valid = true;
    full.external_power_active_low = true;
    const BatterySnapshot full_snapshot = evaluate_battery(full);
    expect(full_snapshot.charge_state == BatteryChargeState::kFull && full_snapshot.full_led,
           "confirmed external power plus >=4.15V may assert LED_FULL");

    BatteryInputs critical{};
    critical.adc_pin_millivolts = 1600U;
    critical.external_power_signal_valid = true;
    const BatterySnapshot critical_snapshot = evaluate_battery(critical);
    expect(critical_snapshot.low && critical_snapshot.critical &&
               critical_snapshot.charge_state == BatteryChargeState::kOnBattery,
           "3.2V battery produces low and critical protection state");
}

void test_goodbye_static_frame_contract()
{
    using namespace spark::ui;
    using namespace spark::ui::screens;

    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    Canvas canvas(pixels.data(), 320, 240);
    draw_goodbye(canvas);

    const int text_width = canvas.text_width(
        kGoodbyeText, kGoodbyeTextSize, kGoodbyeTextWeight);
    int cursor_x = kGoodbyeTextCenterX - text_width / 2;
    expect(cursor_x >= 0 && cursor_x + text_width <= 320,
           "Goodbye text is horizontally centered without clipping");

    const char* cursor = kGoodbyeText;
    while (*cursor != '\0') {
        const std::uint32_t codepoint = decode_utf8(cursor);
        const FontGlyph* glyph = find_glyph(
            codepoint, kGoodbyeTextSize, kGoodbyeTextWeight);
        expect(glyph != nullptr,
               "every Goodbye character exists in the exact 28 px bold font");
        if (glyph == nullptr) {
            continue;
        }

        const int left = cursor_x + glyph->x_offset;
        const int top = kGoodbyeTextBaselineY + glyph->y_offset;
        expect(left >= 0 && left + glyph->width <= 320 &&
                   top >= 0 && top + glyph->height <= 240,
               "every Goodbye glyph bounding box remains inside the framebuffer");

        if (codepoint != static_cast<std::uint32_t>(' ')) {
            bool rendered = false;
            for (int y = top; y < top + glyph->height && !rendered; ++y) {
                for (int x = left; x < left + glyph->width; ++x) {
                    if (canvas.pixel(x, y) != colors::kBlack) {
                        rendered = true;
                        break;
                    }
                }
            }
            expect(rendered,
                   "every non-space Goodbye glyph is present in the final framebuffer");
        }
        cursor_x += glyph->advance;
    }
}

void test_voice_recording_45_second_contract()
{
    using namespace spark::app::voice_recording_limits;
    expect(kSampleRate == 16000U, "voice recording remains 16 kHz PCM");
    expect(kMaxDurationMs == 45000U,
           "voice recording continues beyond 15 and 30 seconds to 45 seconds");
    expect(kMaxSampleCount == 720000U,
           "45-second mono sample count is bounded");
    expect(kMaximumPcmBytes == 1440000U,
           "45-second signed 16-bit mono buffer size is safe and bounded");
}

void expect(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void test_ec11_page_local_navigation()
{
    spark::app::AppState state;
    state.show_home();
    expect(state.screen() == spark::app::AppScreen::kHome,
           "first root page is HOME");
    expect(state.on_ec11_click(50).visual_changed &&
               state.screen() == spark::app::AppScreen::kSubjectMenu,
           "HOME click restores SUBJECT_MENU");
    state.on_red_short(75);
    expect(state.screen() == spark::app::AppScreen::kHome,
           "SUBJECT_MENU RED returns HOME");

    spark::app::AppState focus;
    focus.show_home();
    focus.on_ec11_click(100);
    expect(focus.screen() == spark::app::AppScreen::kSubjectMenu,
           "HOME exposes existing focus selection");
    focus.on_ec11_rotation(1, 200);
    focus.on_ec11_click(300);
    expect(focus.screen() == spark::app::AppScreen::kActivityMenu, "SUBJECT_MENU -> ACTIVITY_MENU");
    focus.on_ec11_rotation(1, 400);
    focus.on_ec11_click(500);
    expect(focus.screen() == spark::app::AppScreen::kReadyToStart, "ACTIVITY_MENU -> READY_TO_START");
    expect(!focus.on_ec11_click(750).visual_changed,
           "READY EC11 click does not bypass GREEN confirmation");
    const auto start = focus.on_green_short(1000000);
    expect(start.action == spark::app::AppAction::kStart, "READY GREEN starts Focus");
    expect(focus.screen() == spark::app::AppScreen::kRunning, "READY -> RUNNING");
    expect(!focus.on_ec11_click(2000000).visual_changed, "RUNNING click has no hidden global action");
    focus.on_red_short(3000000);
    expect(focus.screen() == spark::app::AppScreen::kCompleteConfirm, "RUNNING RED -> CONFIRM");
    expect(!focus.on_ec11_click(3500000).visual_changed,
           "CONFIRM EC11 click does not bypass GREEN confirmation");
    const auto complete = focus.on_green_short(4000000);
    expect(complete.action == spark::app::AppAction::kComplete, "CONFIRM GREEN completes Focus");

    spark::app::AppState browse;
    browse.show_home();
    browse.on_ec11_rotation(1, 150);
    expect(browse.screen() == spark::app::AppScreen::kSchedule,
           "HOME rotation -> SCHEDULE");
    browse.configure_schedule(12U, 7U);
    expect(browse.on_ec11_click(200).visual_changed, "SCHEDULE click enters day detail");
    expect(browse.screen() == spark::app::AppScreen::kScheduleDay, "SCHEDULE -> SCHEDULE_DAY");
    browse.configure_schedule_day_scroll(500U, 220U, 22U);
    expect(browse.schedule_scroll_px() == 220U, "detail starts near current slot");
    browse.on_ec11_rotation(2, 250);
    expect(browse.schedule_scroll_px() == 264U &&
               browse.screen() == spark::app::AppScreen::kScheduleDay,
           "detail rotation scrolls without leaving schedule");
    browse.on_ec11_rotation(-1, 260);
    expect(browse.schedule_scroll_px() == 242U, "detail scrolls upward");
    browse.on_red_short(270);
    expect(browse.screen() == spark::app::AppScreen::kSchedule, "detail RED returns preview");
    browse.on_ec11_rotation(1, 300);
    expect(browse.screen() == spark::app::AppScreen::kAchievements, "SCHEDULE rotation -> ACHIEVEMENTS");
    expect(browse.on_ec11_click(400).visual_changed &&
               browse.screen() == spark::app::AppScreen::kWeeklySummary,
           "ACHIEVEMENTS click routes to weekly summary");

    spark::app::AppState voice;
    voice.show_home();
    voice.on_ec11_rotation(1, 450);
    expect(voice.screen() == spark::app::AppScreen::kSchedule,
           "second root page is SCHEDULE");
    voice.on_ec11_rotation(1, 475);
    expect(voice.screen() == spark::app::AppScreen::kAchievements,
           "third root page is ACHIEVEMENTS");
    voice.on_ec11_rotation(1, 500);
    expect(voice.screen() == spark::app::AppScreen::kTimer,
           "fourth root page is TIMER");
    voice.on_ec11_rotation(1, 525);
    expect(voice.screen() == spark::app::AppScreen::kAlarm,
           "fifth root page is ALARM");
    voice.on_ec11_rotation(1, 550);
    expect(voice.screen() == spark::app::AppScreen::kVoiceHome,
           "sixth root page is VOICE_HOME");
    voice.on_ec11_rotation(1, 560);
    expect(voice.screen() == spark::app::AppScreen::kHome,
           "root carousel contains exactly six pages");
    voice.on_ec11_rotation(-1, 575);
    const auto voice_start = voice.on_ec11_click(600);
    expect(voice_start.action == spark::app::AppAction::kVoiceStart &&
               voice.screen() == spark::app::AppScreen::kListening,
           "VOICE_HOME click starts LISTENING");
}

void test_local_timer_model_and_routing()
{
    using spark::app::AppAction;
    using spark::app::AppScreen;
    using spark::app::AppState;

    expect(spark::app::sanitize_timer_minutes(0U, false) == 15U,
           "missing NVS timer value defaults to 15 minutes");
    expect(spark::app::sanitize_timer_minutes(0U) == 15U &&
               spark::app::sanitize_timer_minutes(181U) == 15U,
           "invalid NVS timer values default to 15 minutes");
    expect(spark::app::sanitize_timer_minutes(35U) == 35U,
           "valid previous timer value is restored");

    AppState state;
    state.configure_timer_last_minutes(15U);
    state.show_home();
    state.on_ec11_rotation(3, 0);
    expect(state.screen() == AppScreen::kTimer, "HOME -> SCHEDULE -> ACHIEVEMENTS -> TIMER");
    expect(state.timer_last_minutes() == 15U, "first TIMER root shows 15 minutes");
    state.on_ec11_click(10);
    expect(state.screen() == AppScreen::kTimerSet &&
               state.timer_selected_minutes() == 15U,
           "TIMER click enters TIMER_SET at 15 minutes");
    state.on_ec11_rotation(1, 20);
    expect(state.timer_selected_minutes() == 16U, "15 CW -> 16");
    state.on_ec11_rotation(1, 30);
    expect(state.timer_selected_minutes() == 17U, "16 CW -> 17");
    state.on_ec11_rotation(-1, 40);
    expect(state.timer_selected_minutes() == 16U, "17 CCW -> 16");

    constexpr std::int64_t start_us = 1000000LL;
    const auto started = state.on_green_short(start_us);
    expect(started.action == AppAction::kTimerStart &&
               state.screen() == AppScreen::kTimer && state.timer_running(),
           "GREEN starts local timer and returns to TIMER root");
    expect(state.timer_end_us() == start_us + 16LL * 60LL * 1000000LL,
           "timer uses an absolute esp_timer deadline");
    expect(state.timer_remaining_seconds(start_us) == 16U * 60U &&
               state.timer_remaining_seconds(start_us + 1000000LL) == 16U * 60U - 1U,
           "remaining time derives from absolute deadline");
    expect(state.timer_remaining_seconds(state.timer_end_us() - 1000000LL) == 1U &&
               state.timer_remaining_seconds(state.timer_end_us()) == 0U,
           "timer reaches 00:01 then 00:00 from the deadline");

    state.on_ec11_rotation(2, start_us + 2000000LL);
    expect(state.screen() == AppScreen::kVoiceHome && state.timer_running(),
           "timer continues while browsing another root page");
    state.on_ec11_rotation(1, start_us + 3000000LL);
    expect(state.screen() == AppScreen::kHome && state.timer_running(),
           "six-root carousel remains available while timer runs");

    const auto alarm = state.on_tick(state.timer_end_us());
    expect(alarm.action == AppAction::kTimerAlarmStart &&
               state.screen() == AppScreen::kTimerAlarm && state.timer_alarm_active(),
           "00:00 enters TIMER_ALARM from another root page");
    expect(!state.on_ec11_rotation(1, state.timer_end_us()).visual_changed,
           "encoder rotation does not dismiss alarm");
    const auto dismissed = state.on_ec11_click(state.timer_end_us());
    expect(dismissed.action == AppAction::kTimerAlarmStop &&
               state.screen() == AppScreen::kTimer && !state.timer_alarm_active(),
           "EC11 click dismisses alarm and returns TIMER root");

    AppState bounds;
    bounds.configure_timer_last_minutes(15U);
    bounds.show_home();
    bounds.on_ec11_rotation(3, 0);
    bounds.on_ec11_click(0);
    bounds.on_ec11_rotation(-1000, 0);
    expect(bounds.timer_selected_minutes() == 1U, "timer lower boundary clamps to 1");
    bounds.on_ec11_rotation(1000, 0);
    expect(bounds.timer_selected_minutes() == 180U, "timer upper boundary clamps to 180");
    bounds.on_ec11_rotation(-150, 0);
    expect(bounds.timer_selected_minutes() == 30U, "timer can select 30 minutes");
    bounds.on_green_short(start_us);
    expect(bounds.timer_end_us() == start_us + 30LL * 60LL * 1000000LL,
           "30 minute deadline is exact");
    expect(bounds.timer_remaining_seconds(start_us + 23LL * 60LL * 1000000LL) == 7U * 60U,
           "30 minute timer has 07:00 remaining after 23 minutes");
    const auto cancelled = bounds.on_red_short(start_us + 23LL * 60LL * 1000000LL);
    expect(cancelled.action == AppAction::kTimerCancel &&
                bounds.screen() == AppScreen::kTimer && !bounds.timer_running() &&
                !bounds.timer_alarm_active() && bounds.timer_end_us() == 0 &&
                bounds.timer_last_minutes() == 30U && !bounds.running(),
            "TIMER root RED immediately cancels without touching focus state");
    bounds.on_ec11_click(start_us);
    expect(bounds.screen() == AppScreen::kTimerSet &&
               bounds.timer_selected_minutes() == 30U,
           "cancel preserves last minutes for the next setting");
    bounds.on_green_short(start_us + 1);
    bounds.on_ec11_rotation(3, start_us + 2);
    expect(bounds.screen() == AppScreen::kHome && bounds.timer_running(),
           "timer can continue in background on HOME");
    const auto background_red = bounds.on_red_short(start_us + 3);
    expect(background_red.action == AppAction::kNone && bounds.timer_running(),
           "background timer does not hijack HOME RED");
    bounds.on_ec11_rotation(-3, start_us + 4);
    expect(bounds.screen() == AppScreen::kTimer,
           "user can rotate back to TIMER to cancel");
    bounds.on_red_short(start_us + 5);
    expect(!bounds.timer_running() && bounds.timer_end_us() == 0,
           "TIMER RED cancels after returning from HOME");

    AppState paused;
    paused.configure_timer_last_minutes(30U);
    paused.show_home();
    paused.on_ec11_rotation(3, 0);
    paused.on_ec11_click(0);
    paused.on_green_short(start_us);
    constexpr std::int64_t pause_us = start_us + 11LL * 60LL * 1000000LL + 23LL * 1000000LL;
    const auto pause = paused.on_ec11_click(pause_us);
    expect(pause.action == AppAction::kTimerPause && paused.timer_paused() &&
               !paused.timer_running() && paused.timer_remaining_seconds(pause_us) == 1117U,
           "TIMER click pauses exactly at 18:37 remaining");
    expect(paused.timer_end_us() == 0 && paused.timer_paused_remaining_us() == 1117LL * 1000000LL,
           "paused TIMER invalidates the old deadline and freezes microseconds");
    const std::int64_t ten_minutes_later = pause_us + 10LL * 60LL * 1000000LL;
    expect(paused.timer_remaining_seconds(ten_minutes_later) == 1117U &&
               paused.on_tick(ten_minutes_later).action == AppAction::kNone &&
               !paused.timer_alarm_active(),
           "paused TIMER remains 18:37 and never alarms past old deadline");
    paused.on_ec11_rotation(3, ten_minutes_later);
    expect(paused.screen() == AppScreen::kHome && paused.timer_paused(),
           "paused TIMER can remain frozen while browsing other roots");
    paused.on_ec11_rotation(-3, ten_minutes_later);
    const auto resume = paused.on_ec11_click(ten_minutes_later);
    expect(resume.action == AppAction::kTimerResume && paused.timer_running() &&
               !paused.timer_paused() &&
               paused.timer_end_us() == ten_minutes_later + 1117LL * 1000000LL,
           "resume creates a fresh deadline from frozen remaining time");
    expect(paused.timer_remaining_seconds(ten_minutes_later + 1000000LL) == 1116U,
           "resumed TIMER continues 18:37 to 18:36");
    paused.on_ec11_click(ten_minutes_later + 1000000LL);
    expect(paused.timer_paused(), "running TIMER can pause a second time");
    const auto paused_cancel = paused.on_red_short(ten_minutes_later + 1000000LL);
    expect(paused_cancel.action == AppAction::kTimerCancel && !paused.timer_active() &&
               paused.timer_paused_remaining_us() == 0 && paused.timer_last_minutes() == 30U,
           "paused TIMER RED cancels immediately and preserves last minutes");
}

void test_timer_visual_fixture()
{
    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    const spark::ui::HeaderModel header{"08/20  周四", "16:27"};
    spark::ui::screens::draw_timer_root(canvas, header, 15U, false, false, 0U);
    std::size_t timer_value_pixels = 0U;
    for (int y = 90; y < 180; ++y) {
        for (int x = 80; x < 240; ++x) {
            if (canvas.pixel(x, y) != spark::ui::colors::kBackground) {
                ++timer_value_pixels;
            }
        }
    }
    expect(timer_value_pixels > 100U,
           "TIMER root renders a large central 15");
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "TIMER root retains common header divider");
    spark::ui::screens::draw_timer_root(canvas, header, 35U, true, false, 2099U);
    std::size_t countdown_pixels = 0U;
    for (int y = 90; y < 175; ++y) {
        for (int x = 50; x < 270; ++x) {
            if (canvas.pixel(x, y) != spark::ui::colors::kBackground) {
                ++countdown_pixels;
            }
        }
    }
    expect(countdown_pixels > 20U,
           "running TIMER renders remaining time");
    spark::ui::screens::draw_timer_alarm(canvas, header, 35U);
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "TIMER alarm retains product visual system");
    const char* timer_copy =
        "分钟按旋钮设置倒计时计时中后提醒你设置倒计时旋转调节每格"
        "绿键开始红键返回剩余时间取消确认时间到了停止提醒";
    while (*timer_copy != '\0') {
        const std::uint32_t codepoint = spark::ui::decode_utf8(timer_copy);
        expect(spark::ui::find_glyph(codepoint, 18, spark::ui::FontWeight::kRegular) != nullptr,
               "TIMER Chinese product copy is present in CJK18");
    }
}

void test_green_red_rules()
{
    spark::app::AppState state;
    state.show_focus_selection();
    state.on_ec11_click(2);
    state.on_ec11_click(3);
    expect(state.on_green_short(1000000).action == spark::app::AppAction::kStart,
           "READY + GREEN = START");
    expect(state.screen() == spark::app::AppScreen::kRunning, "GREEN start screen");
    state.on_red_short(2000000);
    expect(state.screen() == spark::app::AppScreen::kCompleteConfirm,
           "RUNNING + RED = COMPLETE_CONFIRM");
    state.on_red_short(3000000);
    expect(state.screen() == spark::app::AppScreen::kRunning,
           "COMPLETE_CONFIRM + RED = CANCEL");
    state.on_red_short(4000000);
    expect(state.on_green_short(5000000).action == spark::app::AppAction::kComplete,
           "COMPLETE_CONFIRM + GREEN = COMPLETE");
}

void test_focus_absolute_background_and_timer_isolation()
{
    using spark::app::AppScreen;
    spark::app::AppState state;
    state.show_home();
    state.on_ec11_click(0);
    state.on_ec11_click(0);
    state.on_ec11_click(0);
    state.on_green_short(0);
    expect(state.running() && state.elapsed_seconds(1000000LL) == 1U &&
               state.elapsed_seconds(62000000LL) == 62U &&
               state.elapsed_seconds(3599000000LL) == 3599U &&
               state.elapsed_seconds(3600000000LL) == 3600U,
           "Focus elapsed is derived from one absolute monotonic start");
    state.on_ec11_rotation(1, 600000000LL);
    expect(state.screen() == AppScreen::kSchedule && state.running(),
           "Focus RUNNING rotation leaves to ROOT without stopping Focus");
    state.on_ec11_rotation(-1, 900000000LL);
    expect(state.screen() == AppScreen::kHome && state.running() &&
               state.elapsed_seconds(900000000LL) == 900U,
           "HOME reports the same active Focus after background navigation");
    state.on_ec11_click(900000000LL);
    expect(state.screen() == AppScreen::kRunning && state.running(),
           "HOME click returns to the one active Focus instead of starting another");

    state.on_ec11_rotation(3, 901000000LL);
    expect(state.screen() == AppScreen::kTimer && state.running(),
           "Focus can navigate to independent TIMER root");
    state.on_ec11_click(901000000LL);
    state.on_green_short(901000000LL);
    state.on_ec11_click(902000000LL);
    expect(state.timer_paused() && state.running() &&
               state.elapsed_seconds(1200000000LL) == 1200U,
           "Timer pause does not pause Focus count-up");
    state.on_ec11_rotation(3, 1200000000LL);
    state.on_ec11_click(1200000000LL);
    state.on_red_short(1200000001LL);
    expect(state.screen() == AppScreen::kCompleteConfirm && state.timer_paused(),
           "Focus RED semantics remain COMPLETE_CONFIRM while Timer stays paused");
    state.on_red_short(1200000002LL);
    expect(state.screen() == AppScreen::kRunning && state.running(),
           "canceling Focus completion keeps elapsed running");
}

void test_root_indicators_and_weekly_summary()
{
    char indicator[8]{};
    const char* expected[]{"1/6", "2/6", "3/6", "4/6", "5/6", "6/6"};
    for (std::uint8_t page = 1U; page <= 6U; ++page) {
        spark::ui::screens::format_root_page_indicator(
            indicator, sizeof(indicator), page);
        expect(std::strcmp(indicator, expected[page - 1U]) == 0,
                "root page indicator matches fixed six-page order");
    }

    std::vector<std::uint8_t> root_pixels(320U * 240U * 2U);
    spark::ui::Canvas root_canvas(root_pixels.data(), 320, 240);
    const spark::ui::HeaderModel root_header{"08/20  周四", "16:27"};
    const auto indicator_hash = [&]() {
        std::uint64_t hash = 1469598103934665603ULL;
        for (int y = 50; y < 76; ++y) {
            for (int x = 260; x < 301; ++x) {
                hash ^= root_canvas.pixel(x, y);
                hash *= 1099511628211ULL;
            }
        }
        return hash;
    };
    std::uint64_t rendered_indicators[6]{};
    spark::ui::screens::draw_home(
        root_canvas, root_header, {"16:00-18:00", "当前时间段安排"},
        {{"", ""}, "数学 · 刷题", "00:00", spark::ui::SubjectColor::kMath},
        false, "");
    rendered_indicators[0] = indicator_hash();
    spark::ui::screens::draw_schedule(
        root_canvas, root_header, nullptr, 0U, 0U, "");
    rendered_indicators[1] = indicator_hash();
    spark::ui::DemoModel achievement{};
    achievement.header = root_header;
    achievement.achievement = {"0 小时 00 分", "0 次", ""};
    spark::ui::screens::draw_achievement(root_canvas, achievement);
    rendered_indicators[2] = indicator_hash();
    spark::ui::screens::draw_timer_root(root_canvas, root_header, 15U, false, false, 0U);
    rendered_indicators[3] = indicator_hash();
    spark::app::AlarmModel empty_alarms;
    spark::app::AlarmNow alarm_now{8U, 20U, 3U, 16U, 27U, true};
    spark::ui::screens::draw_alarm_root(
        root_canvas, root_header, empty_alarms, alarm_now);
    rendered_indicators[4] = indicator_hash();
    spark::ui::screens::draw_voice_home(root_canvas, root_header, "");
    rendered_indicators[5] = indicator_hash();
    for (std::size_t first = 0U; first < 6U; ++first) {
        for (std::size_t second = first + 1U; second < 6U; ++second) {
            expect(rendered_indicators[first] != rendered_indicators[second],
                   "each root renderer draws its own page number");
        }
    }
    const char* unified_root_titles = "今日日程今日成就快速计时闹钟";
    while (*unified_root_titles != '\0') {
        const std::uint32_t codepoint = spark::ui::decode_utf8(unified_root_titles);
        expect(spark::ui::find_glyph(
                   codepoint, 22, spark::ui::FontWeight::kBold) != nullptr,
               "all unified root page title glyphs exist at 22px bold");
    }
    expect(spark::ui::screens::kHomeCurrentTimeTextSize >
               spark::ui::screens::kHomeBodyTextSize,
           "HOME current time is the largest text hierarchy");

    char duration[40]{};
    spark::ui::format_duration_zh(45U * 60U, duration, sizeof(duration));
    expect(std::strcmp(duration, "45分钟") == 0, "45min -> 45分钟");
    spark::ui::format_duration_zh(60U * 60U, duration, sizeof(duration));
    expect(std::strcmp(duration, "1小时") == 0, "60min -> 1小时");
    spark::ui::format_duration_zh(80U * 60U, duration, sizeof(duration));
    expect(std::strcmp(duration, "1小时20分钟") == 0, "80min -> 1小时20分钟");
    spark::ui::format_duration_zh(120U * 60U, duration, sizeof(duration));
    expect(std::strcmp(duration, "2小时") == 0, "120min -> 2小时");
    const char* weekly_copy =
        "本周总结总专注时间完成次数日均专注暂无数据暂无本周数据红键返回小时分钟次";
    while (*weekly_copy != '\0') {
        const std::uint32_t codepoint = spark::ui::decode_utf8(weekly_copy);
        expect(
            spark::ui::find_glyph(
                codepoint, 18, spark::ui::FontWeight::kRegular) != nullptr,
            "weekly summary Chinese copy is present in CJK18");
    }

    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    const spark::ui::HeaderModel header{"08/20  周四", "16:27"};
    const spark::ui::WeeklySummaryModel known{
        true, 8U * 3600U + 35U * 60U, 12U, 4U};
    spark::ui::screens::draw_weekly_summary(canvas, header, known, "");
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "weekly summary uses the common product header");
    const auto known_pixels = pixels;

    const spark::ui::WeeklySummaryModel unavailable{};
    spark::ui::screens::draw_weekly_summary(canvas, header, unavailable, "");
    expect(pixels != known_pixels,
           "missing Production weekly fields are explicit rather than fabricated");
}

void test_home_large_current_time_font_and_bounds()
{
    using spark::ui::FontWeight;
    using namespace spark::ui::screens;

    for (char digit = '0'; digit <= '9'; ++digit) {
        expect(
            spark::ui::find_glyph(
                static_cast<std::uint32_t>(digit),
                kHomeCurrentTimeTextSize,
                kHomeCurrentTimeFontWeight) != nullptr,
            "HOME large clock font contains every digit");
    }
    expect(
        spark::ui::find_glyph(
            static_cast<std::uint32_t>(':'),
            kHomeCurrentTimeTextSize,
            kHomeCurrentTimeFontWeight) != nullptr,
        "HOME large clock font contains colon");
    expect(kHomeCurrentTimeFontWeight == FontWeight::kRegular,
           "HOME uses the exact generated 65 px regular numeric face");

    for (char digit = '0'; digit <= '9'; ++digit) {
        expect(
            spark::ui::find_glyph(
                static_cast<std::uint32_t>(digit),
                kHomeFocusElapsedTextSize,
                kHomeFocusElapsedFontWeight) != nullptr,
            "HOME Focus count-up font contains every digit");
    }
    expect(
        spark::ui::find_glyph(
            static_cast<std::uint32_t>(':'),
            kHomeFocusElapsedTextSize,
            kHomeFocusElapsedFontWeight) != nullptr,
        "HOME Focus count-up font contains colon");
    expect(kHomeFocusElapsedFontWeight == FontWeight::kRegular,
           "HOME Focus count-up uses the generated 38 px regular numeric face");

    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    const char* times[]{"00:00", "08:05", "11:30", "18:47", "23:59"};
    for (const char* time_text : times) {
        expect(std::strlen(time_text) == 5U && time_text[2] == ':',
               "HOME model produces a non-empty HH:MM string");
        const HomeTimeBounds bounds = home_time_bounds(canvas, time_text);
        expect(bounds.width > 0 && bounds.width <= 320,
               "HOME large time has a visible width within the LCD");
        expect(bounds.height > 0 && bounds.x >= 0 && bounds.y >= 41 &&
                   bounds.x + bounds.width <= 320 &&
                   bounds.y + bounds.height <= 133,
               "HOME large time bounds stay inside the dedicated visible area");

        std::fill(pixels.begin(), pixels.end(), 0U);
        canvas.draw_text(
            bounds.x, kHomeCurrentTimeBaselineY, time_text,
            kHomeCurrentTimeTextSize, spark::ui::colors::kPrimaryText,
            kHomeCurrentTimeFontWeight);
        bool rendered = false;
        for (int y = 41; y < 133 && !rendered; ++y) {
            for (int x = 0; x < 320; ++x) {
                if (canvas.pixel(x, y) != spark::ui::colors::kBackground) {
                    rendered = true;
                    break;
                }
            }
        }
        expect(rendered, "HOME large current time renders non-background pixels");
    }

    std::fill(pixels.begin(), pixels.end(), 0U);
    const spark::ui::HeaderModel header{"08/26  周三", "19:32"};
    const spark::ui::FocusModel focus{{"", ""}, "数学·刷题", "00:04",
                                      spark::ui::SubjectColor::kMath};
    draw_home(canvas, header, {"18:00-20:00", "科目四"}, focus, true, "");
    bool elapsed_rendered = false;
    for (int y = kHomeFocusElapsedRect.y;
         y < kHomeFocusElapsedRect.y + kHomeFocusElapsedRect.height && !elapsed_rendered;
         ++y) {
        for (int x = kHomeFocusElapsedRect.x;
             x < kHomeFocusElapsedRect.x + kHomeFocusElapsedRect.width;
             ++x) {
            if (canvas.pixel(x, y) != spark::ui::colors::kBackground) {
                elapsed_rendered = true;
                break;
            }
        }
    }
    expect(elapsed_rendered,
           "HOME active Focus count-up creates visible framebuffer pixels");
}

void test_voice_animation_models()
{
    const auto quiet = spark::ui::voice_level_target(80, 200);
    const auto speech = spark::ui::voice_level_target(4200, 12000);
    expect(quiet <= 4, "silence must remain visually small");
    expect(speech > 70, "speech must visibly increase level");
    const auto attack = spark::ui::smooth_voice_level(quiet, 4200, 12000);
    const auto decay = spark::ui::smooth_voice_level(attack, 0, 0);
    expect(attack > quiet, "level attack");
    expect(decay < attack && decay > quiet, "level decay is smooth");
    expect(spark::ui::voice_bar_height(speech, 4, 0) >
               spark::ui::voice_bar_height(quiet, 4, 0),
           "RMS/peak drive bar amplitude");
    expect(spark::ui::sending_dot_index(0) == 0 &&
               spark::ui::sending_dot_index(180) == 1 &&
               spark::ui::sending_dot_index(360) == 2 &&
               spark::ui::sending_dot_index(540) == 3,
           "sending animation is time-driven");

    spark::app::AppState state;
    state.show_voice_home();
    expect(state.on_red_short(0).visual_changed &&
               state.screen() == spark::app::AppScreen::kHome,
           "VOICE_HOME RED returns to HOME even when cloud voice is unavailable");
    expect(state.on_ec11_rotation(1, 1).visual_changed &&
               state.screen() == spark::app::AppScreen::kSchedule,
           "encoder remains responsive after RED exits VOICE_HOME");
    expect(state.on_ec11_rotation(-1, 2).visual_changed &&
               state.screen() == spark::app::AppScreen::kHome,
           "encoder can return HOME after the VOICE_HOME RED exit");
    expect(state.on_ec11_click(3).visual_changed &&
               state.screen() == spark::app::AppScreen::kSubjectMenu,
           "encoder click remains responsive after the VOICE_HOME RED exit");
    expect(state.on_red_short(4).visual_changed &&
               state.screen() == spark::app::AppScreen::kHome,
           "RED remains responsive after navigating away from VOICE_HOME");
    state.show_voice_home();
    expect(state.on_green_short(1).action == spark::app::AppAction::kVoiceStart &&
               state.screen() == spark::app::AppScreen::kListening,
           "first VOICE_HOME GREEN enters LISTENING");
    expect(state.on_green_short(2).action == spark::app::AppAction::kVoiceSubmit,
           "second LISTENING GREEN submits the recording");
    state.cancel_voice();
    expect(state.screen() == spark::app::AppScreen::kVoiceHome, "LISTENING animation exits on cancel");
    state.on_ec11_click(3);
    state.show_voice_sending();
    state.cancel_voice_sending();
    expect(state.screen() == spark::app::AppScreen::kVoiceHome, "SENDING animation exits on cancel");
    state.show_voice_speaking();
    expect(state.on_red_short(3).action == spark::app::AppAction::kVoicePlaybackCancel,
           "SPEAKING RED is local playback cancel");
    state.cancel_voice_playback();
    expect(state.screen() == spark::app::AppScreen::kVoiceHome,
           "SPEAKING animation exits immediately on cancel");

    constexpr std::int64_t error_started_us = 10'000'000LL;
    state.show_voice_error(error_started_us);
    expect(state.screen() == spark::app::AppScreen::kVoiceError,
           "a transient cloud voice failure enters VOICE_ERROR");
    expect(!state.on_tick(error_started_us + 1'999'999LL).visual_changed,
           "voice error remains visible for the complete two-second window");
    expect(state.on_tick(error_started_us + 2'000'000LL).visual_changed &&
               state.screen() == spark::app::AppScreen::kVoiceHome,
           "transient cloud voice failure automatically returns to VOICE_HOME");
    expect(state.on_green_short(error_started_us + 2'000'001LL).action ==
               spark::app::AppAction::kVoiceStart &&
               state.screen() == spark::app::AppScreen::kListening,
           "voice can be retried after a transient network failure");

    spark::app::AppState active_focus_voice;
    expect(active_focus_voice.start_focus_from_voice(
               "math", "math_practice", 1000000LL).action ==
               spark::app::AppAction::kStart,
           "Focus fixture is running before reopening Voice");
    active_focus_voice.show_voice_home();
    expect(active_focus_voice.on_green_short(2000000LL).action ==
               spark::app::AppAction::kVoiceStart &&
               active_focus_voice.screen() == spark::app::AppScreen::kListening,
           "VOICE_HOME GREEN still records while a Focus is active");

    spark::app::AppState repeated_voice;
    for (std::int64_t turn = 0; turn < 3; ++turn) {
        repeated_voice.show_voice_home();
        expect(repeated_voice.on_green_short(100 + turn * 10).action ==
                   spark::app::AppAction::kVoiceStart &&
                   repeated_voice.screen() == spark::app::AppScreen::kListening,
               "repeated voice turns can enter LISTENING");
        expect(repeated_voice.on_red_short(101 + turn * 10).action ==
                   spark::app::AppAction::kVoiceCancel,
               "RED cancels each repeated recording attempt");
        repeated_voice.cancel_voice();
        expect(repeated_voice.screen() == spark::app::AppScreen::kVoiceHome,
               "record cancellation returns each repeated turn to VOICE_HOME");
    }
    repeated_voice.show_voice_speaking();
    repeated_voice.cancel_voice_playback();
    expect(repeated_voice.screen() == spark::app::AppScreen::kVoiceHome &&
               repeated_voice.on_green_short(200).action ==
                   spark::app::AppAction::kVoiceStart,
           "a new recording can start after playback cancellation");
}

void test_pcm_coverage_diagnostic()
{
    const std::size_t expected = spark::app::expected_pcm_bytes(6198U);
    expect(expected == 198336U, "16 kHz mono int16 expected byte count");
    expect(spark::app::pcm_coverage_percent(53760U, expected) == 27U,
           "hardware regression is detected as 27 percent coverage");
    expect(spark::app::pcm_coverage_percent(196608U, expected) >= 99U,
           "near-real-time capture is accepted");
}

void test_pcm_playback_stats()
{
    const std::int16_t samples[]{0, 1000, -1000, 32767, -32768};
    const auto stats = spark::audio::calculate_pcm_stats(samples, 5U);
    expect(stats.sample_count == 5U, "PCM stats sample count");
    expect(stats.peak == 32768U, "PCM stats handle INT16_MIN safely");
    expect(stats.rms > 20000U, "PCM stats RMS is non-zero");
    expect(stats.non_zero_percent_x100 == 8000U, "PCM non-zero percent");
    expect(stats.saturated_percent_x100 == 4000U, "PCM saturation percent");
}

void test_dynamic_voice_volume_mapping_and_editor()
{
    using namespace spark::audio;
    expect(voice_volume_gain_per_mille(0U) == 0U, "0 percent maps to gain 0.000");
    expect(voice_volume_gain_per_mille(50U) == 250U, "50 percent maps to gain 0.250");
    expect(voice_volume_gain_per_mille(100U) == 500U, "100 percent maps to gain 0.500");
    expect(voice_volume_gain_per_mille(105U) == 525U, "105 percent maps to gain 0.525");
    expect(voice_volume_gain_per_mille(110U) == 550U, "110 percent maps to gain 0.550");
    expect(voice_volume_gain_per_mille(115U) == 575U, "115 percent maps to gain 0.575");
    expect(voice_volume_gain_per_mille(120U) == 600U, "120 percent maps to gain 0.600");
    expect(voice_volume_gain_per_mille(125U) == 600U, "125 percent hard-clamps at gain 0.600");
    expect(!voice_volume_percent_valid(125U) &&
               sanitize_voice_volume_percent(125U) == 100U,
           "invalid persisted percent falls back to default 100");
    expect(apply_pcm_gain_per_mille(20000, 525U) == 10500,
           "per-mille path preserves the 0.525 test step");

    for (const std::uint8_t persisted : {100U, 115U, 120U}) {
        expect(sanitize_voice_volume_percent(persisted) == persisted,
               "NVS persistence contract restores legal product values");
    }

    VoiceVolumeEditor editor;
    editor.begin(80U);
    expect(editor.rotate(7) && editor.preview() == 115U,
           "80 plus seven CW detents previews 115");
    expect(editor.cancel() == 80U,
           "RED cancel restores the original 80 percent");
    editor.begin(100U);
    editor.rotate(20);
    expect(editor.preview() == 120U, "CW clamps at 120 percent");
    expect(editor.confirm() == 120U && editor.original() == 120U,
           "EC11 confirm commits preview into the editor state");

    spark::app::AppState state;
    state.show_home();
    state.configure_voice_volume(80U);
    expect(state.on_ec11_long_press(1).visual_changed &&
               state.screen() == spark::app::AppScreen::kSystemStatus,
           "root long press enters SYSTEM_STATUS");
    state.on_ec11_click(2);
    expect(state.screen() == spark::app::AppScreen::kVolumeSetting,
           "SYSTEM_STATUS click enters VOLUME_SETTING");
    expect(state.on_ec11_rotation(7, 3).action == spark::app::AppAction::kVolumePreview &&
               state.voice_volume_percent() == 115U,
           "VOLUME_SETTING CW previews 115 percent");
    expect(state.on_red_short(4).action == spark::app::AppAction::kVolumeRestore &&
               state.voice_volume_percent() == 80U &&
               state.screen() == spark::app::AppScreen::kSystemStatus,
           "VOLUME_SETTING RED restores 80 without leaving system status");
    state.on_ec11_click(5);
    state.on_ec11_rotation(7, 6);
    expect(state.on_ec11_click(7).action == spark::app::AppAction::kVolumeSave &&
               state.voice_volume_percent() == 115U,
           "VOLUME_SETTING EC11 saves 115 percent");
}

void test_home_slot_exclusivity_and_settings()
{
    using spark::app::AppAction;
    using spark::app::AppScreen;
    using spark::app::AppState;
    using spark::ui::PlanModel;

    expect(std::strcmp(
               spark::ui::screens::home_current_slot_text(
                   PlanModel{"10:00-12:00", "408 数据结构"}),
               "408 数据结构") == 0,
           "HOME uses the real current-slot task without an empty placeholder");
    expect(std::strcmp(
               spark::ui::screens::home_current_slot_text(
                   PlanModel{"10:00-12:00", ""}),
               "暂无") == 0 &&
               std::strcmp(
                   spark::ui::screens::home_current_slot_text(
                       PlanModel{"10:00-12:00", "暂无安排"}),
                   "暂无") == 0,
           "HOME empty current slot renders exactly one canonical empty value");
    expect(spark::ui::count_utf8_codepoints("暂无") == 2U,
           "HOME empty text contains exactly two UTF-8 codepoints");
    expect(
        spark::ui::find_glyph(
            0x6682U,
            spark::ui::screens::kHomeBodyTextSize,
            spark::ui::FontWeight::kRegular) != nullptr,
        "HOME font contains glyph 暂");
    expect(
        spark::ui::find_glyph(
            0x65E0U,
            spark::ui::screens::kHomeBodyTextSize,
            spark::ui::FontWeight::kRegular) != nullptr,
        "HOME font contains glyph 无");

    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    const spark::ui::HeaderModel header{"08/24  周一", "13:51"};
    const spark::ui::FocusModel focus{{"", ""}, "", "00:00",
                                      spark::ui::SubjectColor::kMath};
    spark::ui::screens::draw_home(
        canvas, header, {"12:00-14:00", ""}, focus, false, "");
    bool slot_line_has_pixels = false;
    for (int y = 158; y < 184; ++y) {
        for (int x = 0; x < 320; ++x) {
            if (canvas.pixel(x, y) != spark::ui::colors::kBackground) {
                slot_line_has_pixels = true;
                break;
            }
        }
    }
    expect(slot_line_has_pixels,
           "HOME empty slot renders time and 暂无 on its single baseline");
    for (int y = 195; y < 240; ++y) {
        for (int x = 0; x < 320; ++x) {
            expect(canvas.pixel(x, y) == spark::ui::colors::kBackground,
                   "HOME slot preview never creates a second text row");
        }
    }
    expect(spark::ui::screens::kHomeSlotBaselineY == 178,
           "HOME time range and task share the lower single-line baseline");

    spark::ui::screens::draw_home(
        canvas, header, {"12:00-14:00", "数学刷题"}, focus, false, "");
    expect(std::strcmp(
               spark::ui::screens::home_current_slot_text(
                   PlanModel{"12:00-14:00", "数学刷题"}),
               "数学刷题") == 0,
           "HOME task and empty placeholder remain mutually exclusive");

    AppState root_direction;
    root_direction.show_home_root();
    constexpr std::array<AppScreen, 6> clockwise_root_sequence{
        AppScreen::kSchedule,
        AppScreen::kAchievements,
        AppScreen::kTimer,
        AppScreen::kAlarm,
        AppScreen::kVoiceHome,
        AppScreen::kHome,
    };
    for (const AppScreen expected : clockwise_root_sequence) {
        const auto result = root_direction.on_ec11_rotation(1, 1);
        expect(result.visual_changed && root_direction.screen() == expected,
               "physical CW contract advances ROOT pages 1 through 6");
    }
    constexpr std::array<AppScreen, 6> counterclockwise_root_sequence{
        AppScreen::kVoiceHome,
        AppScreen::kAlarm,
        AppScreen::kTimer,
        AppScreen::kAchievements,
        AppScreen::kSchedule,
        AppScreen::kHome,
    };
    for (const AppScreen expected : counterclockwise_root_sequence) {
        const auto result = root_direction.on_ec11_rotation(-1, 1);
        expect(result.visual_changed && root_direction.screen() == expected,
               "physical CCW contract reverses ROOT pages 6 through 1");
    }

    AppState root_wrap;
    root_wrap.show_voice_home();
    for (int cycle = 0; cycle < 1000; ++cycle) {
        const auto result = root_wrap.on_ec11_rotation(1, cycle + 1);
        expect(result.visual_changed && root_wrap.screen() == AppScreen::kHome,
               "VOICE_HOME CW wraps atomically to HOME");
        spark::ui::screens::draw_home(
            canvas, header, {"18:00-20:00", ""}, focus, false, "");
        root_wrap.on_ec11_rotation(-1, cycle + 1001);
        expect(root_wrap.screen() == AppScreen::kVoiceHome,
               "HOME CCW returns to VOICE_HOME for repeated wrap regression");
    }

    using namespace spark::app;
    expect(brightness_percent_valid(20U) && brightness_percent_valid(100U) &&
               !brightness_percent_valid(10U) && !brightness_percent_valid(105U),
           "brightness persistence contract is 20..100 in ten-percent steps");
    BrightnessEditor editor;
    editor.begin(80U);
    expect(editor.rotate(2) && editor.preview() == 100U,
           "brightness CW adjusts by ten percent and clamps at 100");
    editor.rotate(-3);
    expect(editor.preview() == 70U, "brightness CCW adjusts by ten percent");
    editor.cancel();
    expect(editor.preview() == 80U, "brightness RED-style cancel restores original");

    AppState state;
    state.show_home();
    state.configure_brightness(80U);
    state.on_ec11_long_press(2000000);
    expect(state.screen() == AppScreen::kSystemStatus,
           "two-second root long press routes to the settings menu state");
    state.on_ec11_rotation(1, 2000001);
    expect(state.system_settings_index() == 1U, "settings rotation selects brightness");
    state.on_ec11_click(2000002);
    expect(state.screen() == AppScreen::kBrightnessSetting,
           "brightness is the second settings item");
    expect(state.on_ec11_rotation(2, 2000003).action == AppAction::kBrightnessPreview &&
               state.brightness_percent() == 100U,
           "brightness setting previews runtime PWM value");
    expect(state.on_red_short(2000004).action == AppAction::kBrightnessRestore &&
               state.brightness_percent() == 80U &&
               state.screen() == AppScreen::kSystemStatus,
           "brightness RED restores entry value and returns to settings");

    state.on_ec11_rotation(1, 2000005);
    state.on_ec11_click(2000006);
    expect(state.screen() == AppScreen::kWifiSettings,
           "Wi-Fi is the third settings item");
    state.configure_wifi_entry_count(3U);
    state.on_ec11_rotation(2, 2000007);
    expect(state.wifi_entry_index() == 2U &&
               state.on_ec11_click(2000008).action == AppAction::kWifiActivate,
           "Wi-Fi selection dispatches a page-local activation action");
    state.on_red_short(2000009);
    state.on_ec11_rotation(1, 2000010);
    state.on_ec11_click(2000011);
    expect(state.screen() == AppScreen::kDeviceInfo,
           "device information is the fourth and final settings item");
    expect(state.on_red_short(2000012).visual_changed &&
               state.screen() == AppScreen::kSystemStatus,
           "device information RED returns to settings");
}

void test_atomic_home_snapshot_apply()
{
    spark::app::TerminalPlan old_plans[12]{};
    for (int index = 0; index < 12; ++index) {
        old_plans[index].slot_order = index;
        std::snprintf(old_plans[index].start, sizeof(old_plans[index].start),
                      "%02d:00", (4 + index * 2) % 24);
        std::snprintf(old_plans[index].end, sizeof(old_plans[index].end),
                      "%02d:00", (6 + index * 2) % 24);
    }
    old_plans[4].has_content = true;
    std::strcpy(old_plans[4].content, "旧完整任务");

    spark::app::TerminalSnapshot published{};
    spark::app::rebuild_business_snapshot(
        published, old_plans, 12, 4, 0, 0, 0, false, true,
        0, 0, 1, true, true, true);
    std::uint32_t revision = 7U;
    published.revision = revision;

    // START/DASHBOARD_READY/three seconds of network delay do not touch the
    // published object. A bootstrap candidate is built independently.
    spark::app::TerminalPlan new_plans[12]{};
    std::memcpy(new_plans, old_plans, sizeof(old_plans));
    std::strcpy(new_plans[4].content, "数学刷题");
    spark::app::TerminalSnapshot candidate = published;
    spark::app::rebuild_business_snapshot(
        candidate, new_plans, 12, 4, 0, 0, 0, false, true,
        0, 0, 1, true, true, true);
    expect(std::strcmp(published.current_plan_title, "旧完整任务") == 0,
           "sync delay preserves the last complete HOME task");
    expect(published.revision == 7U,
           "intermediate dashboard state does not publish a revision");

    expect(spark::app::apply_complete_terminal_snapshot(
               published, candidate, revision),
           "complete bootstrap candidate publishes once");
    expect(revision == 8U && published.revision == 8U &&
               std::strcmp(published.current_plan_title, "数学刷题") == 0,
           "complete schedule atomically replaces the old HOME snapshot");

    spark::app::TerminalSnapshot empty_candidate = published;
    new_plans[4].has_content = false;
    new_plans[4].content[0] = '\0';
    spark::app::rebuild_business_snapshot(
        empty_candidate, new_plans, 12, 4, 0, 0, 0, false, true,
        0, 0, 1, true, true, true);
    expect(std::strcmp(published.current_plan_title, "数学刷题") == 0,
           "confirmed empty slot is not visible before complete apply");
    expect(spark::app::apply_complete_terminal_snapshot(
               published, empty_candidate, revision) &&
               std::strcmp(published.current_plan_title, "暂无") == 0,
           "confirmed empty slot atomically becomes 暂无");

    const auto business_fingerprint =
        spark::app::terminal_snapshot_content_fingerprint(published);
    published.sync_failure = spark::app::SyncFailure::kHttp;
    published.transport_online = false;
    expect(spark::app::terminal_snapshot_content_fingerprint(published) ==
               business_fingerprint,
           "sync transport metadata cannot trigger an intermediate HOME render");
}

void test_device_info_label_layout()
{
    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    const char* labels[]{"固件", "Wi-Fi", "网络", "Backend", "IP", "数据同步"};
    for (const char* label : labels) {
        expect(
            canvas.text_width(label, spark::ui::screens::kDeviceInfoTextSize) <=
                spark::ui::screens::kDeviceInfoLabelColumnWidth,
            "complete device-info label fits its dedicated column");
        const char* cursor = label;
        while (*cursor != '\0') {
            const auto codepoint = spark::ui::decode_utf8(cursor);
            expect(
                spark::ui::find_glyph(
                    codepoint,
                    spark::ui::screens::kDeviceInfoTextSize,
                    spark::ui::FontWeight::kRegular) != nullptr,
                "device-info label glyph exists");
        }
    }
    expect(
        spark::ui::screens::kDeviceInfoLabelX +
                spark::ui::screens::kDeviceInfoLabelColumnWidth <
            spark::ui::screens::kDeviceInfoValueX,
        "device-info label and value columns cannot overlap");
    spark::ui::screens::draw_device_info(
        canvas,
        {"08/24  周一", "13:51"},
        {"0.1.0", "CMCC 62CE", "已连接", "在线", "192.168.2.69", "正常"});
}

void test_dynamic_ascii_font_fallback()
{
    for (std::uint32_t codepoint = 0x20U; codepoint <= 0x7EU; ++codepoint) {
        const auto* glyph = spark::ui::find_glyph(
            codepoint, 18, spark::ui::FontWeight::kRegular);
        expect(glyph != nullptr, "18 px mixed response ASCII glyph exists");
        expect(glyph->codepoint == codepoint, "ASCII must not fall back to CJK square");
    }
    expect(
        spark::ui::find_glyph('S', 18, spark::ui::FontWeight::kBold) != nullptr,
        "18 px bold ASCII safely falls back to regular Latin glyph");
    expect(
        spark::ui::find_glyph(0x5199U, 18, spark::ui::FontWeight::kRegular) != nullptr,
        "CJK18 remains available for mixed Chinese text");
}

void test_voice_text_viewport()
{
    constexpr const char* mixed = spark::app::kLongVoiceTextFixture;
    constexpr std::size_t kVisibleLines = 6U;
    constexpr int kTextWidth = 272;
    const std::size_t codepoints = spark::ui::count_utf8_codepoints(mixed);
    const std::size_t lines = spark::ui::count_visual_lines(
        mixed, codepoints, kTextWidth, 18);
    const std::string fixture_text(mixed);
    expect(std::strlen(mixed) > 1024U, "hardware fixture exceeds the removed 1024-byte limit");
    expect(std::strlen(mixed) < 16U * 1024U, "hardware fixture fits the 16 KB safety ceiling");
    expect(lines >= 40U, "long mixed fixture lays out to at least 40 visual lines");
    expect(fixture_text.rfind("[START OF FULL RESPONSE]", 0U) == 0U,
           "fixture begins with START marker");
    expect(fixture_text.find("[MIDDLE OF FULL RESPONSE]") != std::string::npos,
           "fixture retains MIDDLE marker");
    expect(fixture_text.find("[END OF FULL RESPONSE]") != std::string::npos,
           "fixture retains END marker");

    const std::size_t max_scroll = spark::ui::text_viewport_max_scroll(
        lines, kVisibleLines);
    std::cout << "HOST_VOICE_RESULT_ENTER fullBytes=" << std::strlen(mixed)
              << " visibleBytes=" << std::strlen(mixed)
              << " codepoints=" << codepoints
              << " visualLines=" << lines
              << " visibleLines=" << kVisibleLines
              << " maxScroll=" << max_scroll
              << " topLine=0\n";
    expect(max_scroll == lines - kVisibleLines, "max scroll derives from the complete layout");
    expect(spark::ui::clamp_text_viewport_top_line(0U, lines, kVisibleLines) == 0U,
           "result first page starts at line zero");
    expect(spark::ui::clamp_text_viewport_top_line(9999U, lines, kVisibleLines) == max_scroll,
           "top line clamps to the dynamic final page");

    auto cursor = spark::ui::begin_text_layout(
        mixed, codepoints, kTextWidth, 18);
    spark::ui::TextVisualLine line{};
    std::size_t counted = 0U;
    std::string last_line;
    while (spark::ui::next_visual_line(&cursor, &line)) {
        // An explicit newline can produce an intentional empty visual line;
        // non-empty lines must remain bounded by the viewport width.
        expect(line.pixel_width <= kTextWidth, "wrapped line stays inside right margin");
        last_line.assign(line.text, line.byte_length);
        ++counted;
    }
    expect(counted == lines, "layout and count passes agree");
    expect(last_line.find("[END OF FULL RESPONSE]") != std::string::npos,
           "the final visual line contains the END marker");
    expect(
        spark::ui::playback_visible_codepoints(codepoints, 2000U, 4000U) > 0U &&
            spark::ui::playback_visible_codepoints(codepoints, 2000U, 4000U) < codepoints,
        "VOICE_SPEAKING progressively reveals the response");
    expect(
        spark::ui::playback_visible_codepoints(codepoints, 4000U, 4000U) == codepoints,
        "playback completion exposes the full final line");

    spark::ui::VoiceTextVisibility handoff{};
    handoff.reset(1500U, 500U);
    handoff.visible_bytes = 900U;
    handoff.visible_codepoints = 300U;
    handoff.force_complete();
    std::cout << "HOST_VOICE_TEXT_FORCE_COMPLETE beforeVisibleBytes=900"
              << " fullBytes=" << handoff.full_bytes
              << " afterVisibleBytes=" << handoff.visible_bytes << '\n';
    expect(handoff.full_bytes == 1500U && handoff.visible_bytes == 1500U,
           "VOICE_PLAYBACK_DONE forces visible bytes to the full 1500-byte response");
    expect(handoff.full_codepoints == 500U && handoff.visible_codepoints == 500U,
           "VOICE_RESULT no longer retains the last partial Speaking codepoint count");

    spark::app::AppState state;
    state.show_voice_speaking();
    state.update_voice_response_layout(10U, kVisibleLines);
    expect(state.voice_response_top_line() == 4U,
           "VOICE_SPEAKING auto-follows the latest line");
    expect(state.on_ec11_rotation(-2, 1).visual_changed,
            "VOICE_SPEAKING CCW scroll is page-local");
    expect(!state.voice_response_auto_follow() &&
               state.voice_response_top_line() == 2U,
           "manual upward scroll pauses auto-follow");
    state.update_voice_response_layout(12U, kVisibleLines);
    expect(state.voice_response_top_line() == 2U,
           "new speaking lines preserve the manually selected top line");
    state.on_ec11_rotation(4, 2);
    expect(state.voice_response_auto_follow() &&
               state.voice_response_top_line() == 6U,
           "CW to bottom resumes auto-follow");
    state.update_voice_response_layout(lines, kVisibleLines);
    expect(state.voice_response_top_line() == max_scroll,
           "new lines stay bottom-followed after resume");

    state.show_voice_result(3, lines, kVisibleLines);
    expect(state.voice_response_top_line() == 0U,
           "VOICE_RESULT always resets to the first visual line");
    expect(!state.on_tick(3000000).visual_changed &&
               state.screen() == spark::app::AppScreen::kVoiceResult,
           "completed response remains visible instead of timing out");
    expect(!state.on_green_short(3000001).visual_changed &&
               state.screen() == spark::app::AppScreen::kVoiceResult,
           "GREEN cannot exit VOICE_RESULT");
    expect(!state.on_ec11_click(3000002).visual_changed &&
               state.screen() == spark::app::AppScreen::kVoiceResult,
           "EC11 click cannot exit VOICE_RESULT");
    const auto first_result_scroll = state.on_ec11_rotation(1, 4);
    expect(first_result_scroll.visual_changed &&
                first_result_scroll.action == spark::app::AppAction::kNone &&
                state.voice_response_top_line() == 1U,
            "VOICE_RESULT CW scrolls down and requests the established full redraw path");
    state.update_voice_response_layout(lines, kVisibleLines);
    expect(state.voice_response_top_line() == 1U,
           "full-page redraw layout refresh does not reset RESULT topLine");
    state.on_ec11_rotation(static_cast<int>(max_scroll + 10U), 5);
    expect(state.voice_response_top_line() == max_scroll,
           "CW reaches the page containing the final line");
    state.on_ec11_rotation(-static_cast<int>(max_scroll + 10U), 6);
    expect(state.voice_response_top_line() == 0U,
           "CCW returns to the START page");
    expect(state.on_red_short(7).visual_changed &&
                state.screen() == spark::app::AppScreen::kVoiceHome,
            "RED SHORT is the explicit VOICE_RESULT exit");

    spark::app::AppState twenty_line_result;
    twenty_line_result.show_voice_result(8, 20U, kVisibleLines);
    expect(twenty_line_result.voice_response_top_line() == 0U,
           "20-line RESULT starts at top line zero");
    expect(twenty_line_result.voice_response_line_count() == 20U,
           "20-line RESULT retains the complete layout size");
    expect(twenty_line_result.voice_response_max_scroll() == 14U,
           "20 visible lines with a six-line viewport produce maxScroll 14");
    for (std::size_t expected = 1U; expected <= 14U; ++expected) {
        const auto scroll = twenty_line_result.on_ec11_rotation(1, 9);
        expect(scroll.visual_changed &&
                   scroll.action == spark::app::AppAction::kNone,
               "each changed RESULT topLine requests the established full redraw");
        expect(twenty_line_result.voice_response_top_line() == expected,
               "RESULT CW increments topLine exactly once");
    }
    const auto bottom_clamp = twenty_line_result.on_ec11_rotation(1, 10);
    expect(!bottom_clamp.visual_changed &&
               bottom_clamp.action == spark::app::AppAction::kNone &&
               twenty_line_result.voice_response_top_line() == 14U,
           "RESULT CW clamps at maxScroll without a redundant redraw");
    for (std::size_t expected = 13U;; --expected) {
        const auto scroll = twenty_line_result.on_ec11_rotation(-1, 11);
        expect(scroll.visual_changed &&
                   scroll.action == spark::app::AppAction::kNone,
               "each reverse RESULT scroll requests the established full redraw");
        expect(twenty_line_result.voice_response_top_line() == expected,
               "RESULT CCW decrements topLine exactly once");
        if (expected == 0U) break;
    }
    const auto top_clamp = twenty_line_result.on_ec11_rotation(-1, 12);
    expect(!top_clamp.visual_changed &&
               top_clamp.action == spark::app::AppAction::kNone &&
               twenty_line_result.voice_response_top_line() == 0U,
           "RESULT CCW clamps at zero without a redundant redraw");
}

void test_beijing_clock_from_rfc3339()
{
    spark::app::LocalClock clock;
    expect(clock.set_server_time("2026-08-19T08:09:30.123456Z", 0),
           "RFC3339 fractional UTC server time");
    char date[32]{};
    char time[8]{};
    expect(clock.refresh(0, date, sizeof(date), time, sizeof(time)), "initial clock render");
    expect(std::strcmp(time, "16:09") == 0, "UTC converts to Asia/Shanghai");
    expect(clock.refresh(31LL * 1000LL * 1000LL, date, sizeof(date), time, sizeof(time)),
           "clock advances from monotonic time");
    expect(std::strcmp(time, "16:10") == 0, "minute advances without dashboard sync");

    spark::app::LocalClock offset_clock;
    expect(offset_clock.set_server_time("2026-08-19T03:09:30.9-05:00", 0),
           "RFC3339 negative offset");
    offset_clock.refresh(0, date, sizeof(date), time, sizeof(time));
    expect(std::strcmp(time, "16:09") == 0, "offset converts to Beijing time");
    expect(!offset_clock.set_server_time("2026-08-19T16:09:30", 0),
           "timezone-less server time rejected");
}

void test_device_voice_optional_audio_field()
{
    expect(spark::network::text_only_audio_content_type_valid(false, false),
           "production may omit optional audioContentType");
    expect(spark::network::text_only_audio_content_type_valid(true, true),
           "fixture may emit explicit audioContentType null");
    expect(!spark::network::text_only_audio_content_type_valid(true, false),
           "text-only mode rejects a non-null audio content type");
}

void test_schedule_layout_and_full_day_scroll()
{
    using spark::ui::ScheduleItem;
    constexpr const char* kLongTask =
        "今天要做的事情很多，我需要先完成英语学习，然后继续 Spark 项目，晚上还要整理今天的学习记录。";

    const ScheduleItem short_items[]{
        {"14:00-16:00", "英语"},
        {"16:00-18:00", "Spark"},
        {"18:00-20:00", "复盘"},
    };
    expect(spark::ui::schedule_overview_whole_item_count(short_items, 3U, 0U) == 3U,
           "overview admits three complete short rows");

    const ScheduleItem long_items[]{
        {"14:00-16:00", kLongTask},
        {"16:00-18:00", "暂无"},
    };
    const std::size_t long_lines = spark::ui::schedule_task_visual_lines(long_items[0]);
    expect(long_lines >= 4U, "long UTF-8 task wraps to multiple visual lines");
    expect(spark::ui::schedule_row_height(long_items[0]) <=
               spark::ui::kScheduleViewportHeight,
           "five-line fixture fits as one complete overview item");
    expect(spark::ui::schedule_overview_whole_item_count(long_items, 2U, 0U) == 1U,
           "overview is WHOLE_ITEM_OR_NOTHING");
    expect(spark::ui::kScheduleTaskX >
               spark::ui::kScheduleContentLeft + spark::ui::kScheduleTimeColumnWidth,
           "task column cannot overwrite time column");
    expect(spark::ui::kScheduleTaskX + spark::ui::kScheduleTaskWidth ==
               spark::ui::kScheduleContentRight,
           "task column keeps the right safe boundary");

    const char* time_cursor = "14:00-16:00";
    while (*time_cursor != '\0') {
        const auto codepoint = spark::ui::decode_utf8(time_cursor);
        expect(
            spark::ui::find_glyph(
                codepoint,
                spark::ui::kScheduleTimeTextSize,
                spark::ui::FontWeight::kRegular) != nullptr,
            "schedule time uses a font containing every digit/separator glyph");
    }
    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    expect(
        canvas.text_width(
            "14:00-16:00", spark::ui::kScheduleTimeTextSize) <=
            spark::ui::kScheduleSeparatorX - spark::ui::kScheduleTimeX,
        "complete schedule time fits before the separator");
    spark::ui::screens::draw_schedule(
        canvas,
        {"08/20  周四", "16:27"},
        long_items,
        2U,
        0U,
        "");
    std::size_t time_pixels = 0U;
    for (int y = spark::ui::kScheduleViewportTop;
         y < spark::ui::kScheduleViewportTop + 30; ++y) {
        for (int x = spark::ui::kScheduleTimeX;
             x < spark::ui::kScheduleSeparatorX; ++x) {
            if (canvas.pixel(x, y) != spark::ui::colors::kBackground) ++time_pixels;
        }
    }
    expect(time_pixels > 40U, "schedule root physically renders a visible time column");

    ScheduleItem full_day[12]{};
    char labels[12][16]{};
    for (std::size_t index = 0U; index < 12U; ++index) {
        std::snprintf(
            labels[index], sizeof(labels[index]), "%02u:00-%02u:00",
            static_cast<unsigned>(index * 2U),
            static_cast<unsigned>((index + 1U) * 2U));
        full_day[index] = {labels[index], index == 7U ? kLongTask : "暂无"};
    }
    expect(std::strcmp(full_day[0].time, "00:00-02:00") == 0 &&
               std::strcmp(full_day[11].time, "22:00-24:00") == 0,
           "full day has all boundary slots");
    const int max_scroll = spark::ui::schedule_max_scroll_px(full_day, 12U);
    expect(max_scroll > 0, "dynamic timeline is scrollable");
    const int initial = spark::ui::schedule_initial_scroll_px(full_day, 12U, 7U);
    expect(initial > 0 && initial <= max_scroll,
           "day entry positions near the current slot");

    spark::app::AppState scroll;
    scroll.show_home();
    scroll.on_ec11_rotation(1, 1);
    scroll.on_ec11_click(1);
    scroll.configure_schedule_day_scroll(
        static_cast<std::size_t>(max_scroll), 0U,
        static_cast<std::size_t>(spark::ui::kScheduleLineHeight));
    scroll.on_ec11_rotation(1000, 2);
    expect(scroll.schedule_scroll_px() == static_cast<std::size_t>(max_scroll),
           "CW reaches 22:00-24:00 content bottom");
    scroll.on_ec11_rotation(-1000, 3);
    expect(scroll.schedule_scroll_px() == 0U,
           "CCW returns to 00:00-02:00 content top");
}

void test_voice_visual_system_fixture()
{
    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    const spark::ui::HeaderModel header{"08/20  周四", "16:27"};

    spark::ui::screens::draw_voice_home(canvas, header, "");
    expect(canvas.pixel(160, 82) == spark::ui::colors::kBackground,
           "VOICE_HOME outer blue microphone ring is removed");
    expect(canvas.pixel(160, 105) != spark::ui::colors::kBackground,
           "VOICE_HOME keeps the microphone icon itself");
    expect(spark::ui::find_glyph('S', 22, spark::ui::FontWeight::kBold) != nullptr,
           "VOICE_HOME Spark AI title font exists");
    const auto expect_text_glyphs = [](const char* text, int size, spark::ui::FontWeight weight) {
        const char* cursor = text;
        while (*cursor != '\0') {
            const auto codepoint = spark::ui::decode_utf8(cursor);
            expect(spark::ui::find_glyph(codepoint, size, weight) != nullptr,
                   "voice product copy has no missing glyphs");
        }
    };
    expect_text_glyphs("Spark AI正在听你说正在回答", 22, spark::ui::FontWeight::kBold);
    expect_text_glyphs(
        "你好，我在。按下旋钮开始说话"
        "说完按绿色按钮 · 红键取消正在思考…请稍候",
        18,
        spark::ui::FontWeight::kRegular);
    for (int x = 0; x < 320; ++x) {
        for (int y = 208; y < 232; ++y) {
            expect(canvas.pixel(x, y) == spark::ui::colors::kBackground,
                   "VOICE_HOME obsolete subtitle band is empty");
        }
    }

    spark::ui::VoicePageModel listening{
        spark::ui::VoiceState::kListening, nullptr, 0U, 240U,
        "00:03", nullptr, nullptr, 68U};
    listening.header = header;
    spark::ui::screens::draw_voice_page(canvas, listening);
    expect(canvas.pixel(160, 101) != spark::ui::colors::kBackground,
           "LISTENING reuses the voice orb language");
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "LISTENING keeps the unified header divider");

    spark::ui::VoicePageModel sending{
        spark::ui::VoiceState::kProcessing, nullptr, 0U, 360U};
    sending.header = header;
    spark::ui::screens::draw_voice_page(canvas, sending);
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "VOICE_SENDING keeps the unified header");

    const char* response = "这是完整回答。Spark AI 会继续保留全文滚动。";
    spark::ui::VoicePageModel result{
        spark::ui::VoiceState::kResult,
        response,
        spark::ui::count_utf8_codepoints(response),
        0U};
    result.header = header;
    spark::ui::screens::draw_voice_page(canvas, result);
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "VOICE_RESULT uses the same header without changing its viewport");
}

void test_volume_setting_visual_fixture()
{
    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    const spark::ui::HeaderModel header{"08/20  周四", "16:27"};
    spark::ui::screens::draw_volume_setting(canvas, header, 100U);
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "volume setting keeps the unified header");
    spark::ui::screens::draw_volume_setting(canvas, header, 115U);
    std::size_t warning_pixels = 0U;
    for (int y = 120; y < 200; ++y) {
        for (int x = 20; x < 300; ++x) {
            if (canvas.pixel(x, y) == spark::ui::colors::kWarning) ++warning_pixels;
        }
    }
    expect(warning_pixels > 20U,
           "105..120 percent renders an orange high-volume test warning");
    spark::ui::screens::draw_system_settings(canvas, header, 0U);
    expect(canvas.pixel(160, 40) == spark::ui::colors::kDivider,
           "system status renders saved test-range volume with common header");
}

void test_backend_dto_to_terminal_snapshot()
{
    spark::app::TerminalPlan plans[12]{};
    for (int index = 0; index < 12; ++index) {
        plans[index].slot_order = index;
        std::snprintf(plans[index].start, sizeof(plans[index].start), "%02d:00:00", (4 + index * 2) % 24);
        std::snprintf(plans[index].end, sizeof(plans[index].end), "%02d:00:00", (6 + index * 2) % 24);
    }
    const std::string full_backend_task =
        "今天我要先把英语单词背完，然后继续完善 Spark 小台子的 UI，晚上还要整理今天的学习记录。"
        "这段内容用于确认 App、设备快照、日程模型和 UI 之间不会再生成预览或静默截断。";
    plans[5].has_content = true;
    std::snprintf(plans[5].content, sizeof(plans[5].content), "%s", full_backend_task.c_str());
    plans[6].has_content = true;
    std::strcpy(plans[6].content, "英语阅读");

    spark::app::TerminalSnapshot snapshot{};
    spark::app::rebuild_business_snapshot(
        snapshot, plans, 12, 5, 3660, 3, 0, false, true,
        28800, 12, 4, true, true, true);
    expect(snapshot.source == spark::app::SnapshotSource::kDeviceApiLive, "real DTO is LIVE");
    expect(std::strcmp(snapshot.current_plan_title, full_backend_task.c_str()) == 0,
           "current plan comes from backend DTO");
    expect(std::strcmp(snapshot.next_plan_title, "英语阅读") == 0,
           "next plan comes from backend DTO");
    expect(snapshot.schedule_count == 12U, "all backend slots remain browsable");
    expect(std::strcmp(snapshot.schedule[snapshot.schedule_current_index].title,
                       full_backend_task.c_str()) == 0,
           "schedule detail starts at current real slot");
    expect(std::strcmp(snapshot.schedule[0].time, "00:00-02:00") == 0 &&
               std::strcmp(snapshot.schedule[11].time, "22:00-24:00") == 0,
           "backend business-day slots are reordered into a complete civil day");
    expect(snapshot.completed_focus_seconds == 3660 && snapshot.completed_count == 3,
           "todayStats mapping");
    expect(snapshot.weekly_stats_available &&
               snapshot.weekly_completed_focus_seconds == 28800U &&
               snapshot.weekly_completed_count == 12U &&
               snapshot.weekly_elapsed_natural_days == 4U,
           "weeklyStats mapping");
    expect(std::strcmp(spark::app::business_data_status(snapshot), "") == 0,
           "live data has no stale badge");

    spark::app::rebuild_business_snapshot(
        snapshot, plans, 12, 5, 3660, 3, 0, false, true,
        28800, 12, 4, true, false, false);
    expect(std::strcmp(snapshot.current_plan_title, full_backend_task.c_str()) == 0,
           "offline keeps last successful real data");
    expect(std::strcmp(spark::app::business_data_status(snapshot), "OFFLINE · STALE") == 0,
           "offline cache is explicit");
    expect(std::strcmp(snapshot.current_plan_title, "写数学") != 0,
           "demo data cannot overwrite real backend data");

    spark::app::TerminalSnapshot empty{};
    empty.source = spark::app::SnapshotSource::kDeviceApiWaiting;
    empty.transport_online = false;
    expect(std::strcmp(spark::app::business_data_status(empty), "OFFLINE · NO DATA") == 0,
           "offline without cache is explicit");
}

void test_dashboard_snapshot_change_filter()
{
    spark::app::TerminalPlan plans[12]{};
    for (int index = 0; index < 12; ++index) {
        plans[index].slot_order = index;
        std::snprintf(plans[index].start, sizeof(plans[index].start), "%02d:00", index * 2);
        std::snprintf(plans[index].end, sizeof(plans[index].end), "%02d:00", (index + 1) * 2);
    }
    std::strcpy(plans[5].content, "保持不变的日程");
    plans[5].has_content = true;

    spark::app::TerminalSnapshot snapshot{};
    spark::app::rebuild_business_snapshot(
        snapshot, plans, 12, 5, 3600, 2, 4, true, true,
        28800, 12, 4, true, true, true);
    const std::uint64_t original =
        spark::app::terminal_snapshot_content_fingerprint(snapshot);

    std::strcpy(snapshot.date_and_weekday, "08/20 周四");
    std::strcpy(snapshot.time, "16:31");
    expect(
        spark::app::terminal_snapshot_content_fingerprint(snapshot) == original,
        "clock-only dashboard refresh does not publish a full-page data revision");

    std::strcpy(snapshot.current_plan_title, "真正变化的日程");
    expect(
        spark::app::terminal_snapshot_content_fingerprint(snapshot) != original,
        "business dashboard change publishes a UI data revision");

    snapshot.current_plan_title[0] = '\0';
    const std::uint64_t before_weekly_change =
        spark::app::terminal_snapshot_content_fingerprint(snapshot);
    ++snapshot.weekly_completed_count;
    expect(
        spark::app::terminal_snapshot_content_fingerprint(snapshot) != before_weekly_change,
        "weeklyStats change publishes a UI data revision");
}

void test_weekly_stats_validation_and_zero_data()
{
    spark::app::WeeklyStatsValues values{};
    expect(spark::app::validate_weekly_stats(28800.0, 12.0, 4.0, values),
           "valid Production weeklyStats is accepted");
    expect(values.completed_focus_seconds == 28800U &&
               values.completed_count == 12U &&
               values.elapsed_natural_days == 4U,
           "weeklyStats values preserve backend aggregate");
    expect(spark::app::weekly_daily_average_seconds(values) == 7200U,
           "8 hours through Thursday averages to 2 hours");

    expect(spark::app::validate_weekly_stats(0.0, 0.0, 4.0, values),
           "real zero weekly data remains available");
    expect(spark::app::weekly_daily_average_seconds(values) == 0U,
           "zero weekly data averages to zero");
    char duration[32]{};
    spark::ui::format_duration_zh(values.completed_focus_seconds, duration, sizeof(duration));
    expect(std::strcmp(duration, "0分钟") == 0, "zero weekly focus renders as 0分钟");

    expect(!spark::app::validate_weekly_stats(1.0, 1.0, 0.0, values),
           "missing or zero elapsedNaturalDays is unavailable");
    expect(!spark::app::validate_weekly_stats(1.5, 1.0, 4.0, values),
           "fractional counters are rejected rather than truncated");
    expect(!spark::app::validate_weekly_stats(1.0, -1.0, 4.0, values),
           "negative weekly values are rejected");
}

void test_voice_device_commands_home_focus_and_alarm()
{
    using namespace spark::app;
    AppState state;
    state.show_voice_home();
    const auto timer = state.start_timer_from_voice(3U, 1000000LL);
    expect(timer.action == AppAction::kTimerStart && state.timer_running() &&
               state.timer_duration_minutes() == 3U &&
               state.screen() == AppScreen::kTimer,
           "voice START_TIMER enters running three-minute TIMER");

    state.show_voice_home();
    const auto focus = state.start_focus_from_voice(
        "english", "english_practice", 2000000LL);
    expect(focus.action == AppAction::kStart && state.running() &&
               state.screen() == AppScreen::kHome &&
               std::strcmp(state.selected_activity().focus_label, "英语·刷题") == 0,
           "voice START_FOCUS enters HOME with stable English practice activity");
    expect(state.elapsed_seconds(62000000LL) == 60U,
           "HOME active focus uses absolute positive elapsed time");
    const auto completed = state.stop_focus_from_voice(62000000LL);
    expect(completed.action == AppAction::kComplete && !state.running() &&
               state.last_completed().completed &&
               state.last_completed().duration_seconds == 60U,
           "voice STOP_FOCUS produces normal completed payload for achievements");

    AppState reconciled;
    expect(reconciled.restore_active_focus("math_practice", 17U, 20000000LL) &&
               reconciled.running() &&
               reconciled.elapsed_seconds(23000000LL) == 20U,
           "Backend currentFocus RUNNING restores one absolute local count-up");
    expect(reconciled.start_focus_from_voice(
               "math", "math_practice", 24000000LL).action == AppAction::kNone &&
               reconciled.elapsed_seconds(24000000LL) == 21U,
           "an existing Backend active Focus prevents a duplicate voice START");
    expect(reconciled.clear_active_focus_from_backend() && !reconciled.running() &&
               !reconciled.last_completed().completed,
           "a complete Backend snapshot clears stale local Focus without creating duplicate stats");
    expect(!reconciled.clear_active_focus_from_backend(),
           "an already-cleared Backend Focus reconcile is idempotent");

    AlarmModel model;
    AlarmEntry weekly{};
    weekly.hour = 7U;
    weekly.minute = 30U;
    weekly.recurrence = AlarmRecurrence::kWeekly;
    weekly.weekday_mask = 1U | 2U | 4U;
    std::snprintf(weekly.label, sizeof(weekly.label), "晨间闹钟");
    expect(model.add(weekly) && model.count() == 1U,
           "weekly alarm stores Monday Tuesday Wednesday mask");
    std::size_t due_index = 99U;
    expect(model.due("08/25", 1U, 7U, 30U, 100U, &due_index) && due_index == 0U,
           "weekly alarm fires on selected Tuesday");
    model.mark_fired(due_index, 100U);
    expect(!model.due("08/25", 1U, 7U, 30U, 100U, &due_index),
           "alarm never fires twice in one minute");
    expect(!model.due("08/26", 3U, 7U, 30U, 101U, &due_index),
           "weekly alarm stays silent on unselected Thursday");

    AppState alarm_state;
    alarm_state.configure_alarm_now({8U, 25U, 1U, 6U, 0U, true, 2026U});
    alarm_state.show_home();
    alarm_state.on_ec11_rotation(4, 0);
    expect(alarm_state.screen() == AppScreen::kAlarm,
            "ALARM is independent fifth ROOT page");
    alarm_state.on_ec11_click(0);
    expect(alarm_state.screen() == AppScreen::kAlarmList,
            "ALARM root click opens the shared alarm list");
    alarm_state.on_green_short(0);
    expect(alarm_state.screen() == AppScreen::kAlarmCreate,
            "empty ALARM list GREEN opens manual creator");
    alarm_state.on_ec11_click(0);
    alarm_state.on_ec11_rotation(30, 0);
    alarm_state.on_ec11_click(0);
    alarm_state.on_ec11_rotation(1, 0);
    const auto saved = alarm_state.on_green_short(0);
    expect(saved.action == AppAction::kAlarmCreated &&
                alarm_state.screen() == AppScreen::kAlarmList &&
                alarm_state.alarms().count() == 1U,
            "manual encoder alarm saves without touching TIMER");
    expect(alarm_state.alarms().at(0U).hour == 6U &&
               alarm_state.alarms().at(0U).minute == 30U &&
               alarm_state.alarms().at(0U).recurrence == AlarmRecurrence::kDaily,
           "manual ALARM create captures hour, minute, and repeat mode");

    const auto voice_alarm = alarm_state.add_alarm_from_voice(
        8U, 15U, AlarmRecurrence::kOnce, "2026-08-26", 0U, "起床");
    expect(voice_alarm.action == AppAction::kAlarmCreated &&
                alarm_state.alarms().count() == 2U,
            "voice SET_ALARM enters the same AlarmModel used by the manual list");
    alarm_state.on_ec11_click(0);
    expect(alarm_state.screen() == AppScreen::kAlarmList &&
               alarm_state.alarms().count() == 2U,
           "voice-created alarm is immediately visible through ALARM_LIST state");
    alarm_state.show_alarm_root();
    const auto ring = alarm_state.check_alarm_due(
        "08/26", 2U, 8U, 15U, 777U);
    expect(ring.action == AppAction::kAlarmRingStart &&
               alarm_state.screen() == AppScreen::kAlarmRinging &&
               alarm_state.alarms().count() == 2U &&
               alarm_state.alarms().at(1U).enabled,
           "one-time voice alarm remains identifiable and enabled while ringing");
    const auto dismiss = alarm_state.on_red_short(0);
    expect(dismiss.action == AppAction::kAlarmRingStop &&
                alarm_state.screen() == AppScreen::kAlarm &&
                alarm_state.alarms().count() == 1U &&
                alarm_state.alarms().at(0U).recurrence == AlarmRecurrence::kDaily,
            "dismissing one-time alarm removes it while preserving recurring alarms");

    AlarmModel startup_cleanup;
    AlarmEntry yesterday{};
    yesterday.hour = 7U;
    yesterday.minute = 0U;
    yesterday.recurrence = AlarmRecurrence::kOnce;
    std::snprintf(yesterday.once_date, sizeof(yesterday.once_date), "2026-08-24");
    std::snprintf(yesterday.label, sizeof(yesterday.label), "昨天");
    AlarmEntry earlier_today = yesterday;
    std::snprintf(earlier_today.once_date, sizeof(earlier_today.once_date), "2026-08-25");
    std::snprintf(earlier_today.label, sizeof(earlier_today.label), "今天已过");
    AlarmEntry same_minute = earlier_today;
    same_minute.hour = 15U;
    same_minute.minute = 33U;
    std::snprintf(same_minute.label, sizeof(same_minute.label), "当前分钟");
    AlarmEntry tomorrow = same_minute;
    std::snprintf(tomorrow.once_date, sizeof(tomorrow.once_date), "2026-08-26");
    std::snprintf(tomorrow.label, sizeof(tomorrow.label), "明天");
    AlarmEntry unknown_date = same_minute;
    unknown_date.once_date[0] = '\0';
    std::snprintf(unknown_date.label, sizeof(unknown_date.label), "旧版未知日期");
    AlarmEntry recurring = same_minute;
    recurring.recurrence = AlarmRecurrence::kDaily;
    recurring.once_date[0] = '\0';
    std::snprintf(recurring.label, sizeof(recurring.label), "每天");
    expect(startup_cleanup.add(yesterday) && startup_cleanup.add(earlier_today) &&
               startup_cleanup.add(same_minute) && startup_cleanup.add(tomorrow) &&
               startup_cleanup.add(unknown_date) && startup_cleanup.add(recurring),
           "expired cleanup fixture fills the six-entry AlarmStore");
    expect(startup_cleanup.cleanup_expired_once("2026-08-25", 15U, 33U) == 2U &&
               startup_cleanup.count() == 4U,
           "startup cleanup removes yesterday and strictly earlier today ONE_SHOT alarms");
    expect(std::strcmp(startup_cleanup.at(0U).label, "当前分钟") == 0 &&
               std::strcmp(startup_cleanup.at(1U).label, "明天") == 0 &&
               std::strcmp(startup_cleanup.at(2U).label, "旧版未知日期") == 0 &&
               startup_cleanup.at(3U).recurrence == AlarmRecurrence::kDaily,
           "cleanup preserves current-minute, future, unknown-date, and recurring alarms");
    const AlarmPersistedData cleaned_data = startup_cleanup.export_data();
    AlarmModel cleaned_reboot;
    expect(cleaned_reboot.import_data(cleaned_data) && cleaned_reboot.count() == 4U,
           "cleaned AlarmStore export persists without expired ONE_SHOT records after reboot");

    AlarmModel cancel_all;
    AlarmEntry cancel_one = tomorrow;
    std::snprintf(cancel_one.label, sizeof(cancel_one.label), "待删一");
    AlarmEntry cancel_two = recurring;
    std::snprintf(cancel_two.label, sizeof(cancel_two.label), "待删二");
    expect(cancel_all.add(cancel_one) && cancel_all.add(cancel_two) &&
               cancel_all.count() == 2U && cancel_all.remove_all() == 2U &&
               cancel_all.count() == 0U,
           "CANCEL_ALL_ALARMS clears every AlarmModel entry");
    const AlarmPersistedData cancel_all_data = cancel_all.export_data();
    AlarmModel cancel_all_reboot;
    expect(cancel_all_reboot.import_data(cancel_all_data) && cancel_all_reboot.count() == 0U,
           "CANCEL_ALL_ALARMS persists an empty store across reboot");

    AppState cancel_specific;
    const auto add_cancel_fixture = [&](std::uint8_t hour,
                                        AlarmRecurrence recurrence,
                                        const char* date,
                                        std::uint8_t mask,
                                        const char* label) {
        return cancel_specific.add_alarm_from_voice(
            hour, 0U, recurrence, date, mask, label).action ==
            AppAction::kAlarmCreated;
    };
    expect(add_cancel_fixture(8U, AlarmRecurrence::kOnce, "2026-08-28", 0U, "明天") &&
               add_cancel_fixture(8U, AlarmRecurrence::kOnce, "2026-08-29", 0U, "后天") &&
               add_cancel_fixture(8U, AlarmRecurrence::kDaily, "", 0U, "每天") &&
               add_cancel_fixture(19U, AlarmRecurrence::kOnce, "2026-08-27", 0U, "今晚") &&
               cancel_specific.alarms().count() == 4U,
           "specific cancel fixture has distinct date/time/recurrence alarms");
    const std::uint32_t tomorrow_id = cancel_specific.alarms().at(0U).id;
    std::uint32_t removed_id = 0U;
    std::size_t match_count = 0U;
    expect(cancel_specific.remove_alarm_from_voice(
               8U, 0U, AlarmRecurrence::kOnce, "2026-08-28", 0U,
               removed_id, match_count).action == AppAction::kAlarmDelete &&
               removed_id == tomorrow_id && match_count == 1U &&
               cancel_specific.alarms().count() == 3U &&
               std::strcmp(cancel_specific.alarms().at(0U).once_date, "2026-08-29") == 0,
           "CANCEL_ALARM removes only the unique exact alarmId");

    const AlarmPersistedData before_not_found = cancel_specific.alarms().export_data();
    removed_id = 0U;
    match_count = 0U;
    expect(cancel_specific.remove_alarm_from_voice(
               9U, 0U, AlarmRecurrence::kOnce, "2026-08-28", 0U,
               removed_id, match_count).action == AppAction::kNone &&
               removed_id == 0U && match_count == 0U &&
               cancel_specific.alarms().count() == before_not_found.count,
           "CANCEL_ALARM not-found never creates or deletes an alarm");

    expect(add_cancel_fixture(19U, AlarmRecurrence::kOnce, "2026-08-27", 0U, "今晚重复") &&
               cancel_specific.alarms().count() == 4U,
           "duplicate exact target is retained for ambiguity test");
    removed_id = 0U;
    match_count = 0U;
    expect(cancel_specific.remove_alarm_from_voice(
               19U, 0U, AlarmRecurrence::kOnce, "2026-08-27", 0U,
               removed_id, match_count).action == AppAction::kNone &&
               match_count == 2U && cancel_specific.alarms().count() == 4U,
           "CANCEL_ALARM refuses ambiguous duplicate targets");
    const AlarmPersistedData cancel_specific_data = cancel_specific.alarms().export_data();
    AlarmModel cancel_specific_reboot;
    expect(cancel_specific_reboot.import_data(cancel_specific_data) &&
               cancel_specific_reboot.count() == 4U,
           "specific cancel result persists without restoring the deleted alarm");

    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    spark::ui::screens::draw_alarm_root(
        canvas, {"08/25  周二", "20:10"}, AlarmModel{},
        {8U, 25U, 1U, 20U, 10U, true});
    std::size_t empty_text_pixels = 0U;
    for (int y = 120; y < 165; ++y) {
        for (int x = 90; x < 230; ++x) {
            if (canvas.pixel(x, y) != spark::ui::colors::kBackground) {
                ++empty_text_pixels;
            }
        }
    }
    expect(empty_text_pixels > 20U, "empty ALARM root visibly renders 暂无闹钟");
}

void test_alarm_list_create_edit_persistence_and_sorting()
{
    using namespace spark::app;
    const AlarmNow now{8U, 25U, 1U, 6U, 0U, true};
    AlarmModel alarms;

    AlarmEntry daily{};
    daily.hour = 7U;
    daily.minute = 30U;
    daily.recurrence = AlarmRecurrence::kDaily;
    std::snprintf(daily.label, sizeof(daily.label), "晨间");
    AlarmEntry workdays{};
    workdays.hour = 8U;
    workdays.minute = 10U;
    workdays.recurrence = AlarmRecurrence::kWeekly;
    workdays.weekday_mask = 0x1FU;
    std::snprintf(workdays.label, sizeof(workdays.label), "工作日");
    AlarmEntry once{};
    once.hour = 22U;
    once.minute = 30U;
    once.recurrence = AlarmRecurrence::kOnce;
    std::snprintf(once.once_date, sizeof(once.once_date), "2026-08-25");
    std::snprintf(once.label, sizeof(once.label), "睡前");
    expect(alarms.add(daily) && alarms.add(workdays) && alarms.add(once) &&
               alarms.count() == 3U,
           "07:30 daily, 08:10 workday, and 22:30 once share one alarm store");

    AlarmOccurrence next{};
    expect(alarms.next_enabled(now, next) && next.index == 0U &&
               next.minutes_until == 90U,
           "ALARM root chooses the nearest enabled occurrence");
    std::array<std::size_t, kMaximumAlarms> order{};
    expect(alarms.sorted_indices(now, order) == 3U &&
               order[0] == 0U && order[1] == 1U && order[2] == 2U,
           "ALARM list sorts enabled alarms by next trigger time");
    expect(std::strcmp(alarm_repeat_summary(alarms.at(1U)), "工作日") == 0,
           "weekday mask 0x1F renders as 工作日");

    const AlarmPersistedData persisted = alarms.export_data();
    AlarmModel rebooted;
    expect(rebooted.import_data(persisted) && rebooted.count() == 3U &&
               rebooted.at(0U).id == alarms.at(0U).id &&
               rebooted.at(2U).hour == 22U,
           "alarm store export/import simulates reboot persistence");

    AppState state;
    state.configure_alarm_now(now);
    state.configure_alarms(persisted);
    state.show_alarm_root();
    state.on_ec11_click(0);
    expect(state.screen() == AppScreen::kAlarmList &&
               state.alarm_list_selected_index() == 0U,
           "ALARM ROOT click opens list at the nearest alarm");
    state.on_ec11_rotation(2, 0);
    expect(state.alarm_list_selected_index() == 2U,
           "ALARM LIST encoder scroll reaches the third item");
    state.on_ec11_click(0);
    expect(state.screen() == AppScreen::kAlarmEdit,
           "ALARM LIST click edits the selected alarm");
    state.on_ec11_rotation(2, 0);
    state.on_ec11_click(0);
    const auto disabled = state.on_green_short(0);
    expect(disabled.action == AppAction::kAlarmSave &&
               state.alarms().count() == 3U &&
               !state.alarms().at(2U).enabled,
           "editing status disables an alarm without deleting it");

    state.on_ec11_click(0);
    expect(state.screen() == AppScreen::kAlarmEdit,
           "disabled alarm remains editable in the list");
    state.on_ec11_rotation(3, 0);
    state.on_ec11_click(0);
    expect(state.screen() == AppScreen::kAlarmDeleteConfirm,
           "delete selection opens a confirmation screen");
    state.on_red_short(0);
    expect(state.screen() == AppScreen::kAlarmEdit && state.alarms().count() == 3U,
           "RED cancels alarm deletion without mutation");
    state.on_ec11_click(0);
    const auto deleted = state.on_green_short(0);
    expect(deleted.action == AppAction::kAlarmDelete &&
               state.screen() == AppScreen::kAlarmList &&
               state.alarms().count() == 2U,
           "confirmed delete immediately removes one alarm and refreshes the list");

    const char* alarm_text =
        "闹钟暂无已开启列表新建编辑确认删除共个今天明天周一周二周三周四周五周六周日"
        "仅一次每天每周工作日开关时间重复状态开启关闭保存取消旋转设置小时分钟继续选择返回";
    while (*alarm_text != '\0') {
        const std::uint32_t codepoint = spark::ui::decode_utf8(alarm_text);
        expect(spark::ui::find_glyph(
                   codepoint, 18, spark::ui::FontWeight::kRegular) != nullptr,
               "all ALARM body glyphs exist at 18px regular");
    }
    const char* alarm_titles = "闹钟列表新建闹钟编辑闹钟确认删除";
    while (*alarm_titles != '\0') {
        const std::uint32_t codepoint = spark::ui::decode_utf8(alarm_titles);
        expect(spark::ui::find_glyph(
                   codepoint, 22, spark::ui::FontWeight::kBold) != nullptr,
               "all ALARM heading glyphs exist at 22px bold");
    }
    const char* alarm_clock = "07:3008:1022:30";
    while (*alarm_clock != '\0') {
        const std::uint32_t codepoint = spark::ui::decode_utf8(alarm_clock);
        expect(spark::ui::find_glyph(
                   codepoint, 38, spark::ui::FontWeight::kRegular) != nullptr,
               "all ALARM large clock glyphs exist at 38px regular");
    }

    std::vector<std::uint8_t> pixels(320U * 240U * 2U);
    spark::ui::Canvas canvas(pixels.data(), 320, 240);
    spark::ui::screens::draw_alarm_root(
        canvas, {"08/25  周二", "06:00"}, alarms, now);
    std::size_t root_content_pixels = 0U;
    for (int y = 88; y < 229; ++y) {
        for (int x = 24; x < 296; ++x) {
            if (canvas.pixel(x, y) != spark::ui::colors::kBackground) {
                ++root_content_pixels;
            }
        }
    }
    expect(root_content_pixels > 200U,
           "ALARM root renders next time, enabled state, count, and hint visibly");
    spark::ui::screens::draw_alarm_list(
        canvas, {"08/25  周二", "06:00"}, alarms, now, 2U);
    expect(canvas.pixel(15, 190) != spark::ui::colors::kBackground,
           "ALARM LIST third-row selection is visibly scrollable");
}

}  // namespace

int main()
{
    test_bounded_http_capture_and_bootstrap_coalescing();
    test_voice_green_priority_and_upload_progress();
    test_focus_outbox_offline_restart_and_idempotency_contract();
    test_battery_management_model();
    test_deep_sleep_timer_alarm_and_record_contract();
    test_goodbye_static_frame_contract();
    test_voice_recording_45_second_contract();
    test_ec11_page_local_navigation();
    test_local_timer_model_and_routing();
    test_timer_visual_fixture();
    test_green_red_rules();
    test_focus_absolute_background_and_timer_isolation();
    test_root_indicators_and_weekly_summary();
    test_home_large_current_time_font_and_bounds();
    test_voice_animation_models();
    test_pcm_coverage_diagnostic();
    test_pcm_playback_stats();
    test_dynamic_voice_volume_mapping_and_editor();
    test_home_slot_exclusivity_and_settings();
    test_atomic_home_snapshot_apply();
    test_device_info_label_layout();
    test_dynamic_ascii_font_fallback();
    test_voice_text_viewport();
    test_beijing_clock_from_rfc3339();
    test_device_voice_optional_audio_field();
    test_schedule_layout_and_full_day_scroll();
    test_voice_visual_system_fixture();
    test_volume_setting_visual_fixture();
    test_backend_dto_to_terminal_snapshot();
    test_dashboard_snapshot_change_filter();
    test_weekly_stats_validation_and_zero_data();
    test_voice_device_commands_home_focus_and_alarm();
    test_alarm_list_create_edit_persistence_and_sorting();
    std::cout << "PASS: firmware logic tests\n";
    return 0;
}
