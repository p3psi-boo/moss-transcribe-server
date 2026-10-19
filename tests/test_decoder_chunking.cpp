#include "qwen3_decoder.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

static bool close(const std::vector<float>& a, const std::vector<float>& b, double tolerance = 0.01) {
    if (a.empty() || a.size() != b.size()) return false;
    double err = 0, norm = 0;
    float max_abs = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!std::isfinite(b[i])) return false;
        double d = double(a[i]) - b[i];
        err += d * d;
        norm += double(a[i]) * a[i];
        max_abs = std::max(max_abs, float(std::abs(d)));
    }
    const double relative = std::sqrt(err / norm);
    std::printf("relative_l2=%g max_abs=%g\n", relative, max_abs);
    return relative < tolerance;
}

int main(int argc, char** argv) {
    const bool experimental = argc == 2 && std::strcmp(argv[1], "--experimental-q8") == 0;
    if (argc != 1 && !experimental) return 2;
    const char* path = std::getenv("MTD_TEST_GGUF");
    if (!path) return 77;
    mt::ModelLoader model;
    if (!model.load(path)) return 1;
    model.promote_small_f16_to_f32();
    // Isolate cache/chunk arithmetic from shape-dependent activation quantization
    // in Q8 GEMM/GEMV. Q8-weight behavior is covered by end-to-end transcript runs.
    if (ggml_is_quantized(model.tensor("qwen3.blk.0.attn_q.weight")->type)) {
        std::fprintf(stderr, "decoder control test requires F16/F32 weights, not quantized weights\n");
        return 77;
    }
    const int H = model.config().text_hidden, S = 37;
    std::mt19937 rng(2026);
    std::uniform_real_distribution<float> dist(-0.1f, 0.1f);
    std::vector<float> inputs(size_t(H) * S), next(H);
    for (auto& x : inputs) x = dist(rng);
    for (auto& x : next) x = dist(rng);
    std::vector<float> ref, ref_next;
    {
        mt::Qwen3Decoder dec;
        if (!dec.load(model, S + 4) || !dec.prefill(inputs, S, &ref)) return 1;
        ref_next = dec.decode_one(next);
    }
    bool passed = true;
    const std::vector<ggml_type> types = experimental ? std::vector<ggml_type>{GGML_TYPE_Q8_0}
        : std::vector<ggml_type>{GGML_TYPE_F32, GGML_TYPE_F16};
    for (auto type : types) {
        // Chunk invariance compares identical precision/kernel configurations.
        // Cross-precision drift is reported separately, not hidden in a wide tolerance.
        mt::DecoderOptions full_options;
        full_options.kv_type = type;
        full_options.tiled_attention = type != GGML_TYPE_F32;
        std::vector<float> precision_ref, precision_next;
        {
            mt::Qwen3Decoder dec;
            if (!dec.load(model, S + 4, full_options) ||
                !dec.prefill(inputs, S, &precision_ref)) return 1;
            precision_next = dec.decode_one(next);
        }
        std::printf("cross-precision kv=%s versus F32: ", ggml_type_name(type));
        const bool low_drift = close(ref, precision_ref);
        passed &= low_drift;
        if (!low_drift) std::puts("KV precision gate NOT passed on synthetic inputs");
        for (int chunk : {1, 7, 16}) {
            mt::DecoderOptions options;
            options.prefill_chunk = chunk;
            options.kv_type = type;
            options.tiled_attention = type != GGML_TYPE_F32;
            mt::Qwen3Decoder dec;
            if (!dec.load(model, S + 4, options)) return 1;
            std::vector<float> actual;
            if (!dec.prefill(inputs, S, &actual) || dec.past_len() != S) return 1;
            std::printf("chunk=%d kv=%s prefill: ", chunk, ggml_type_name(type));
            passed &= close(precision_ref, actual);
            std::printf("decode: ");
            passed &= close(precision_next, dec.decode_one(next));
            std::vector<float> last;
            if (!dec.prefill_last(inputs, S, &last) || dec.past_len() != S) return 1;
            std::vector<float> expected(actual.end() - H, actual.end());
            passed &= close(expected, last);
        }
    }
    mt::DecoderOptions tiny;
    tiny.max_kv_bytes = 1;
    mt::Qwen3Decoder rejected;
    if (rejected.load(model, S, tiny)) return 1;
    return passed ? 0 : 1;
}
