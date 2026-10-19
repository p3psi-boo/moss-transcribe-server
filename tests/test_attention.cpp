#include "attention.hpp"
#include "backend.hpp"
#include "ggml_extend.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

static std::vector<float> run(int hd, int nq, int nk, ggml_type type, bool tiled) {
    auto ctx = mt::make_ctx(ggml_tensor_overhead() * 64 + ggml_graph_overhead(), true);
    auto* q = ggml_new_tensor_4d(ctx.get(), GGML_TYPE_F32, hd, nq, 16, 1);
    auto* k = ggml_new_tensor_4d(ctx.get(), GGML_TYPE_F32, hd, nk, 8, 1);
    auto* v = ggml_new_tensor_4d(ctx.get(), GGML_TYPE_F32, hd, nk, 8, 1);
    auto* mask = ggml_new_tensor_2d(ctx.get(), GGML_TYPE_F32, nk, nq);
    for (auto* t : {q, k, v, mask}) ggml_set_input(t);
    auto* kt = type == GGML_TYPE_F32 ? k : ggml_cast(ctx.get(), k, type);
    auto* vt = type == GGML_TYPE_F32 ? v : ggml_cast(ctx.get(), v, type);
    auto* out = mt::attention(ctx.get(), q, kt, vt, mask, 1.0f / std::sqrt(float(hd)), tiled);
    ggml_set_output(out);
    auto* graph = ggml_new_graph(ctx.get());
    ggml_build_forward_expand(graph, out);
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    const bool ok = mt::compute_graph_with_inputs(graph, [&] {
        for (auto* t : {q, k, v}) {
            std::vector<float> data(ggml_nelements(t));
            for (auto& x : data) x = dist(rng);
            ggml_backend_tensor_set(t, data.data(), 0, data.size() * sizeof(float));
        }
        std::vector<float> data(size_t(nk) * nq);
        for (int i = 0; i < nq; ++i)
            for (int j = 0; j < nk; ++j)
                data[size_t(i) * nk + j] = j <= nk - nq + i ? 0.0f : -std::numeric_limits<float>::infinity();
        ggml_backend_tensor_set(mask, data.data(), 0, data.size() * sizeof(float));
    });
    std::vector<float> result;
    if (ok) mt::read_tensor_f32(out, &result);
    return result;
}

int main() {
    for (int hd : {64, 128}) for (int nq : {1, 7, 17}) for (int nk : {37, 256}) {
        const auto ref = run(hd, nq, nk, GGML_TYPE_F32, false);
        if (ref.empty()) return 1;
        for (auto type : {GGML_TYPE_F32, GGML_TYPE_F16, GGML_TYPE_Q8_0}) {
            const auto actual = run(hd, nq, nk, type, true);
            if (actual.size() != ref.size()) return 1;
            double error = 0, norm = 0;
            float max_error = 0;
            for (size_t i = 0; i < ref.size(); ++i) {
                if (!std::isfinite(actual[i])) return 1;
                const float d = actual[i] - ref[i];
                error += double(d) * d;
                norm += double(ref[i]) * ref[i];
                max_error = std::max(max_error, std::abs(d));
            }
            const double relative = std::sqrt(error / norm);
            std::printf("hd=%d nq=%d nk=%d kv=%s relative_l2=%.6g max_abs=%.6g\n",
                        hd, nq, nk, ggml_type_name(type), relative, max_error);
            if (relative > 0.025 || max_error > 0.03) return 1;
        }
    }
    return 0;
}
