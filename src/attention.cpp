#include "attention.hpp"
#include "backend.hpp"

#include <stdexcept>

namespace mt {

ggml_tensor* attention(ggml_context* ctx, ggml_tensor* q, ggml_tensor* k,
                       ggml_tensor* v, ggml_tensor* mask, float scale, bool tiled) {
    if (tiled) {
        auto* mask16 = mask ? ggml_cast(ctx, mask, GGML_TYPE_F16) : nullptr;
        auto* out = ggml_flash_attn_ext(ctx, q, k, v, mask16, scale, 0.0f, 0.0f);
        ggml_flash_attn_ext_set_prec(out, GGML_PREC_F32);
        if (!ggml_backend_supports_op(backend(), out)) {
            throw std::runtime_error("tiled attention unsupported for this backend/shape/type");
        }
        return out;
    }
    if (ggml_is_quantized(k->type) || ggml_is_quantized(v->type)) {
        throw std::invalid_argument("quantized KV requires tiled attention");
    }
    auto* scores = ggml_mul_mat(ctx, k, q);
    ggml_mul_mat_set_prec(scores, GGML_PREC_F32);
    auto* probs = ggml_soft_max_ext(ctx, scores, mask, scale, 0.0f);
    auto* vt = ggml_cont(ctx, ggml_transpose(ctx, v));
    auto* out = ggml_mul_mat(ctx, vt, probs);
    ggml_mul_mat_set_prec(out, GGML_PREC_F32);
    return ggml_cont(ctx, ggml_permute(ctx, out, 0, 2, 1, 3));
}

}  // namespace mt
