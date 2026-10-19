# TITAN Xp 验证记录

日期：2026-10-16。在仅暴露一张 TITAN Xp 的 Ubuntu Incus 容器内验证；
不包含多 GPU 并发吞吐测量。

## 环境与证据

- TITAN Xp 12 GiB / sm_61，宿主 NVIDIA 580.178.04。
- Ubuntu 24.04，容器限制 6 vCPU / 5 GiB RAM。
- CUDA nvcc 12.6.85，`CMAKE_CUDA_ARCHITECTURES=61`，`GGML_CUDA_FORCE_MMQ=ON`。
- `cuobjdump` 检查到 sm_61 cubin 和 `IDP.4A.S8.S8` 指令；这是编译证据，
  不是所有层都实际执行该指令的 profiler 证明。
- 上游 / ggml / 权重摘要见 `models.lock.json`。
- 原始日志和结果在本地 `artifacts/validation-20261016/`（Git 忽略）及容器 `artifacts/`。
- CLI SHA-256：`a83bd8e087afad5da6bd2a1851f486cf449448cfdbd5700025041b797349a90b`。

## 数值回归

| 检查 | CPU | TITAN Xp CUDA |
|---|---|---|
| 6 项无模型测试（含 GQA attention） | 通过 | 通过 |
| F16 权重，F32/F16 KV，chunk=1/7/16 与整段控制组 | 通过 | 通过 |
| Q8 KV 精度门禁 | 未通过 | 未通过 |

数值控制使用 37 个随机 embedding，不是有效音频输入。Q8 KV 在 GPU 上相对 F32
的 hidden 相对 L2 为 0.23529；相同 Q8 KV 配置下 chunk=1/7 的偏差也超过 0.01 门槛。
该项独立登记为 `test_decoder_q8_precision`，带 `experimental` label，保留真实失败状态。
F32/F16 的正常回归不以放宽 Q8 阈值换取通过。现阶段 Q8 KV 不作为生产候选。

## 真实音频短回归：Q8 权重

所有结果均生成 EOS，未达到输出上限。以下为每项一次独立进程实测，wall 含模型加载，
不是长期稳态吞吐；第一次运行还受到文件缓存/驱动初始化影响。

| 输入 | KV / attention / prefill chunk | wall 秒 | prefill 秒 | decode 秒 | 采样峰值 MiB |
|---|---|---:|---:|---:|---:|
| 11 s | F32 / eager / 全段 | 3.273 | 0.0363 | 0.4610 | 1451 |
| 11 s | F16 / tiled / 64 | 1.668 | 0.0534 | 0.4278 | 1371 |
| 11 s | Q8 / tiled / 64 | 1.768 | 0.0594 | 0.4837 | 1333 |
| 44 s | F32 / eager / 全段 | 4.173 | 0.0947 | 2.4476 | 1881 |
| 44 s | F16 / tiled / 512 | 3.572 | 0.0898 | 1.8617 | 1591 |
| 44 s | Q8 / tiled / 512 | 3.923 | 0.0988 | 2.1962 | 1453 |

F16 KV 的两条输出均与对应 F32 KV 参考逐字一致，包含时间戳和说话人标签。
Q8 KV 的文字相同，但已有时间戳偏移，且这里更慢。不要只看显存就晋升 Q8 KV。

已通过 PCM 字节比较确认：`long.wav` **恰好是 short.wav 的四次重复**。
这些结果不覆盖真实多说话人长录音。44 s / 3.572 s ≈ 12.3 倍实时只适用于此样本。

## 一小时量级合成上下文容量

```bash
scripts/probe-long-context.sh models/moss-transcribe-q8_0.gguf \
  51648 f16 artifacts/capacity-51648-f16
```

- 51,648 个合成 embedding，F16 KV，prefill chunk=512。
- prefill 71.430797 s；后续一个 decoder step 0.033177 s；整个进程 73.01 s。
- 采样峰值显存 6,933 MiB；最大 RSS 619,380 KiB；退出码 0，输出有限值。
- **只预留一个输出位置**，未包含音频编码、完整输出序列和额外输出 KV 预算。
  这是长上下文容量实验，不是“一小时录音 71 秒转写”的结论。

## Podcast 真实长录音

样本定义见 `corpus/podcasts.json`：YouTube 英文访谈连续 30 分钟，Bilibili 中文
播客完整约 36 分 47 秒。使用原始连续时间轴，不做 VAD 删静音、不跳广告。

```bash
python3 scripts/prepare-podcast.py youtube-karpathy333
python3 scripts/prepare-podcast.py bilibili-aiwanxiang05

MTD_DEVICE=cuda MTD_THREADS=2 python3 scripts/benchmark.py \
  data/podcasts/youtube-karpathy333/audio.wav --kv-type f16 --prefill-chunk 512 \
  --max-new 16000 --timeout 1800 --out artifacts/podcast-youtube-30m-q8weights-f16kv
MTD_DEVICE=cuda MTD_THREADS=2 python3 scripts/benchmark.py \
  data/podcasts/bilibili-aiwanxiang05/audio.wav --kv-type f16 --prefill-chunk 512 \
  --max-new 32768 --timeout 1800 --out artifacts/podcast-bilibili-36m-q8weights-f16kv
```

下载工具：yt-dlp 2026.08.19；音频、平台字幕、原始 metadata 和准备 manifest
均放在忽略的 `data/`，不提交节目内容。manifest 保留 URL、截取区间、格式、
SHA-256 和工具版本。下载按 yt-dlp 的 [官方选项](https://github.com/yt-dlp/yt-dlp#usage-and-options) 执行。
下载和格式转换在管理环境中完成；录音内容不随仓库分发。准备脚本需要
`yt-dlp` 和 `ffmpeg`，也支持 `--yt-dlp 'python3 artifacts/tools/yt-dlp'` 和 `--ffmpeg PATH`。

平台字幕只是辅助参考，不能充当人工转写或 speaker ground truth。
`scripts/analyze-transcript.py` 输出结构诊断和可选字幕代理 WER；不据此宣称 DER/cpCER
或量化无损。原始 EOS 完成状态也不等于内容完整：仍需检查尾部覆盖、漏句和重复。

### YouTube 首轮结果

[Lex Fridman / Andrej Karpathy #333](https://www.youtube.com/watch?v=cdiD-9MMpb0)，
原片 20:00–50:00，连续 1,800 s。首次试跑 WAV 命名为 `audio-1200-3000.wav`；
其 SHA-256 与准备脚本的 `audio.wav` 一致：
`04464d841cc132d74bf238972e65f418c131089249a38d5e27e048ca4e5f5b98`。

- Q8 权重 / F16 KV / chunk=512，输出预算 16,000；实际生成 14,916 token 并到达 EOS。
- wall **352.188 s**，即 **5.11 倍实时**；采样峰值显存 **6,271 MiB**。
- frontend/setup 26.808 s，prefill 15.959 s，decode **308.331 s**。
- 426 个转写片段，2 个 speaker label，133 次标签切换；最后时间戳 1799.73 s。
- 未发现倒序时间戳、越界区间或未解析文本；一处相邻相同文本，仍需听音判断。
- 对平台 en-US 字幕的**代理 WER 8.19%**（446 / 5,446 words）。字幕可能润色口语，
  且切片边界有少量差异；该数值不是人工真值 WER，也未评估 diarization 正确率。

关键性能结论：decode 占 engine time 约 **87.8%**。当前应优先分析长 KV attention
和逐 token 执行/传输，而非仅优化 prefill 或盲目换 Q4。单次测量不是稳态 SLA。

### Bilibili 首轮结果

[AI 万象谈 EP05 — 对话假想核儿](https://www.bilibili.com/video/BV1f2EF61Eq3/)，
完整音频 **2,206.5706875 s**。SHA-256：
`38a9761733a638d0e04ac9b4373c85d419356ad9a1eff5ecd6c1db1bb502d709`。

- Q8 权重 / F16 KV / chunk=512；实际运行将输出预算提高至 **32,768**，
  生成 **9,141 token** 后正常 EOS。
- wall **272.421 s**，即 **8.10 倍实时**；采样峰值显存 **8,877 MiB**。
- frontend/setup 35.298 s，prefill 25.850 s，decode **210.010 s**。
- 143 个转写片段，2 个 speaker label，85 次标签切换；末尾时间戳 2202.37 s。
- 时间轴未发现越界、倒序、未解析文本或相邻重复；尾部留白约 4.20 s。
- 未取得核验过的中文逐字稿或说话人标注，因此不报告 CER / DER。

两项显存不可直接按时长相比：KV 按 prompt + **输出上限**预分配，英文为 16,000，
中文为 32,768。实际生成长度与预算差异也是后续按需 KV 的优化空间。
这两项均为单卡单请求测试，不是双卡并发吞吐、稳态 SLA 或识别精度验收。

### Q8 权重与 F16 权重对照

从英文测试 WAV 的 600–900 s 再取连续 5 分钟（原片 30:00–35:00）。两组均
F16 KV / chunk=512 / 输出预算 8,192，且均正常 EOS。音频 SHA-256：
`4b9ebf08d49396ff5392a502a7ea21771d3ec7e3d652fd12c169238b1994d795`。

| 权重 | wall 秒 | 采样峰值 MiB | 对平台字幕代理 WER |
|---|---:|---:|---:|
| Q8_0 | 28.958 | 2633 | 9.01% |
| F16 | 36.396 | 3439 | 9.58% |

两组规范化文字之间的编辑距离为 **7 / 889 words**（以 F16 输出作分母），
并非逐字无损。平台字幕代理值在 Q8 上略低，也不足以证明量化提高了准确率。
这一小样本支持继续评估 Q8 权重，而不是把所有量化、KV 量化或长录音精度一起判定通过。

复现截取与质量诊断（不更改时间轴速度）：

```bash
ffmpeg -ss 600 -i data/podcasts/youtube-karpathy333/audio.wav -t 300 \
  -c:a pcm_s16le data/podcasts/youtube-karpathy333/quality-1800-2100.wav
python3 scripts/analyze-transcript.py RESULT/transcript.txt --duration 300 \
  --vtt data/podcasts/youtube-karpathy333/source.en-US.vtt --source-offset 1800 \
  --out RESULT/diagnostics.json
```

## 下一步生产门槛

1. 真实长录音通过人工抽检 / 标注集，与官方参考实现比较文字、时间戳和说话人。
2. 输出预算与输入时长共同 admission control，不能用 512/4096 token 上限跑完小时级对话。
3. 移除逐 token CPU logits 往返，常驻 worker；之后再做 encoder 微批和跨任务调度。
4. 两张卡优先独立进程副本，而非跨卡拆一个模型；当前结果均为单 GPU。
5. 持久队列与有限重试已实现；token 级断点、GPU 故障隔离和长期 soak 仍待验证。
