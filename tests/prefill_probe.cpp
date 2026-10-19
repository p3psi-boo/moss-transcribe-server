// Capacity/performance probe, NOT an ASR accuracy test. Synthetic audio embeddings.
#include "qwen3_decoder.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: prefill_probe MODEL TOKENS f16|q8_0\n"); return 2;
    }
    try {
        size_t end = 0;
        const int tokens = std::stoi(argv[2], &end);
        if (argv[2][end] || tokens <= 0 || tokens > 131071) return 2;
        const std::string type = argv[3];
        if (type != "f16" && type != "q8_0") return 2;
        mt::ModelLoader model;
        if (!model.load(argv[1])) return 1;
        model.promote_small_f16_to_f32();
        mt::DecoderOptions options;
        options.prefill_chunk = 512;
        options.kv_type = type == "f16" ? GGML_TYPE_F16 : GGML_TYPE_Q8_0;
        options.tiled_attention = true;
        mt::Qwen3Decoder decoder;
        if (!decoder.load(model, tokens + 1, options)) return 1;
        std::vector<float> input(size_t(tokens) * decoder.hidden());
        for (size_t i = 0; i < input.size(); ++i) input[i] = 0.1f * std::sin(float(i % 65521));
        std::vector<float> last;
        const auto started = std::chrono::steady_clock::now();
        if (!decoder.prefill_last(input, tokens, &last)) return 1;
        const double prefill = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        const auto step = std::chrono::steady_clock::now();
        const auto decoded = decoder.decode_one(last);
        const double decode = std::chrono::duration<double>(std::chrono::steady_clock::now() - step).count();
        if (decoded.size() != size_t(decoder.hidden())) return 1;
        for (float v : decoded) if (!std::isfinite(v)) return 1;
        std::printf("{\"synthetic\":true,\"tokens\":%d,\"kv_type\":\"%s\","
                    "\"prefill_seconds\":%.6f,\"one_decoder_step_seconds\":%.6f}\n",
                    tokens, argv[3], prefill, decode);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what()); return 1;
    }
}
