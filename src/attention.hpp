#pragma once

#include "ggml.h"

namespace mt {

// Q/K/V: [head_dim, sequence, heads, batch]. Result: [head_dim, heads, queries, batch].
// The optional additive mask is [keys, queries], F32. No implicit backend fallback.
ggml_tensor* attention(ggml_context* ctx, ggml_tensor* q, ggml_tensor* k,
                       ggml_tensor* v, ggml_tensor* mask, float scale, bool tiled);

}  // namespace mt
