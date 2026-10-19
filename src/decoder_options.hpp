#pragma once

#include "ggml.h"

#include <cstddef>

namespace mt {

// Defaults preserve the reference path for existing parity fixtures / C API.
struct DecoderOptions {
    int prefill_chunk = 0;  // 0 = whole prompt; CLI uses 512 for long-form work.
    ggml_type kv_type = GGML_TYPE_F32;
    bool tiled_attention = false;
    size_t max_kv_bytes = size_t{8} << 30;
};

}  // namespace mt
