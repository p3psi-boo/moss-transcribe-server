#include "transcribe.hpp"

#include "audio_io.hpp"
#include "audio_encoder.hpp"
#include "audio_span.hpp"
#include "tokenizer.hpp"
#include "generate.hpp"
#include "qwen3_decoder.hpp"
#include "common.hpp"

#include <string>
#include <vector>
#include <chrono>
#include <cstdio>

namespace mt {

static std::string strip(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (unsigned char)s[b] <= ' ') ++b;
    while (e > b && (unsigned char)s[e - 1] <= ' ') --e;
    return s.substr(b, e - b);
}

std::string transcribe_pcm16k(ModelLoader& m, const std::vector<float>& samples,
                              int max_new, const DecoderOptions& options) {
    const auto started = std::chrono::steady_clock::now();
    auto elapsed = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    };
    const Config& c = m.config();
    const int hidden = c.text_hidden;

    // Match the reference's ceil(samples / (hop * encoder_stride * merge)).
    // Reject oversized requests before spending time on the audio encoder.
    const int stride = c.feat_hop * 2 * c.audio_merge_size;
    if (samples.empty() || stride <= 0 || c.feat_n_samples % stride != 0 ||
        max_new <= 0 || max_new >= c.text_max_pos) {
        MT_LOGE("invalid audio, frontend configuration or output budget"); return {};
    }
    const size_t expected_tokens = (samples.size() - 1) / size_t(stride) + 1;
    if (expected_tokens >= size_t(c.text_max_pos)) {
        MT_LOGE("audio exceeds model context"); return {};
    }
    Tokenizer tok;
    if (!tok.load(m)) { MT_LOGE("transcribe_pcm16k: tokenizer load failed"); return {}; }
    std::vector<int32_t> input_ids =
        build_input_ids(tok, c, c.default_prompt, int(expected_tokens));
    if (input_ids.empty() || input_ids.size() > size_t(c.text_max_pos - max_new)) {
        MT_LOGE("prompt plus output budget exceeds model context=%d", c.text_max_pos); return {};
    }
    const int seq = int(input_ids.size());
    // Allocate bounded KV before encoding, so budget failures are fast.
    Qwen3Decoder dec;
    if (!dec.load(m, seq + max_new, options)) return {};

    // 2. Audio front end -> audio_embeds [hidden x n_tokens].
    AudioEncoder aenc(m);
    int n_tokens = 0;
    std::vector<float> audio_embeds = aenc.encode(samples, n_tokens, hidden);
    if (audio_embeds.empty() || n_tokens != int(expected_tokens)) {
        MT_LOGE("transcribe_pcm16k: audio encoding failed");
        return {};
    }

    const double encoder_sec = elapsed();

    // 4. Fuse: embed lookup + masked_scatter audio injection.
    std::vector<float> fused =
        fuse_embeds(m, input_ids, audio_embeds, n_tokens, hidden, c.audio_token_id);
    if (fused.empty()) { MT_LOGE("transcribe_pcm16k: fuse_embeds failed"); return {}; }

    // 5. Greedy generate.
    std::vector<int32_t> new_ids =
        greedy_generate(dec, m, fused, seq, max_new, c.eos_token_id);
    if (new_ids.empty()) { MT_LOGE("transcribe_pcm16k: no tokens generated"); return {}; }
    const bool complete = new_ids.back() == c.eos_token_id;
    std::fprintf(stderr, "MTD_METRICS {\"audio_seconds\":%.6f,\"prompt_tokens\":%d,"
                 "\"generated_tokens\":%zu,\"frontend_encoder_setup_seconds\":%.6f,"
                 "\"inference_seconds\":%.6f,\"complete\":%s}\n",
                 samples.size() / 16000.0, seq, new_ids.size(), encoder_sec, elapsed(),
                 complete ? "true" : "false");
    if (!complete) {
        MT_LOGE("incomplete generation: token limit or decoder failure; result not accepted");
        return {};
    }

    // 6. Decode (skips special tokens, dropping the trailing EOS) + strip.
    std::string text = tok.decode(new_ids);
    return strip(text);
}

std::string transcribe_wav(ModelLoader& m, const std::string& wav_path, int max_new,
                           const DecoderOptions& options) {
    // 1. Load + resample audio to 16 kHz mono, then run the shared PCM core.
    Audio a;
    if (!load_audio_16k_mono(wav_path, a)) {
        MT_LOGE("transcribe_wav: failed to load %s", wav_path.c_str());
        return {};
    }
    return transcribe_pcm16k(m, a.samples, max_new, options);
}

}  // namespace mt
