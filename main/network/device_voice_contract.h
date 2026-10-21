#pragma once

namespace spark::network {

// device-voice-v1 marks audioContentType optional and nullable for text-only
// responses. Jackson NON_NULL therefore legitimately omits it in production.
constexpr bool text_only_audio_content_type_valid(bool present, bool is_null)
{
    return !present || is_null;
}

}  // namespace spark::network
