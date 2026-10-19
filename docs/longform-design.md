# Pascal 长录音执行后端

## 目标与边界

在 Pascal 参考环境上保持 MOSS 的完整录音上下文，用可验证的执行优化改善批处理。
不将 30 秒编码器分块变成独立 ASR 任务，不删除静音，不变更时间标记、RoPE 或提示词。

上游：localai-org/moss-transcribe.cpp `190a569c13b4b247450f2fb3b2a431244e84833e`。
ggml：`eced84c86f8b012c752c016f7fe789adea168e1e`。
工件版本和摘要见 `models.lock.json`。保留上游 MIT 许可；权重沿用模型许可。

## 第一阶段实现

- decoder 分块 prefill：绝对位置和跨块 KV 连续，末块支持非整块长度。
- F32/F16/Q8_0 KV；Q8_0 仅与 tiled attention 配合。
- 复用 ggml `flash_attn_ext` 的 Pascal 路径，不依赖 Python FlashAttention 包。
- 基于实际 shape/dtype 检查 backend 支持，失败时不自动退回 eager。
- prefill 生产路径只传回每块最后一行 hidden，不传回整段 prompt hidden。
- context 和 KV 字节预算校验；在 audio encoder 之前拒绝超预算请求。
- token limit / decode error 视为失败，不把部分结果计入成功吞吐。
- 独立 benchmark 工具保存命令、模型/二进制/音频 SHA-256、退出码、EOS 完成状态、
  wall time、阶段计时、进程最大 RSS、采样 GPU 显存与功耗。

KV 当前仍按 `prompt + max_new` 预分配，不是分页缓存。预算只限制 KV，非整卡显存保证。
eager 保留为小样本参考路径，长录音使用分块 + tiled。

## 验证层次

1. 无模型单元测试：含 64/128 head dimension、GQA、非整齐长度、因果 mask、F16/Q8 KV。
2. F16 权重控制实验：整段/分块 prefill hidden、后续 decode、prefill_last 和预算失败。
3. Q8 权重真实短样本：eager/F32 与 tiled/F16、tiled/Q8 转写对照。
4. 合成 51,648-token prefill：验证一小时音频量级的容量，不是音频识别准确率测试。
5. 后续：真实长录音的 CER/cpCER、时间戳误差和说话人漂移，随后再决定默认量化配方。

Q8 权重在不同矩阵 batch/shape 下可能选择不同的激活量化路径。不能把量化模型
不同 shape 的 hidden 逐位一致当作分块正确性的唯一判据；同时也不能用短样本一致
推导长录音精度无损。保留非量化权重控制组和独立 attention 算子测试。

## 后续阶段

- encoder 微批处理；逐块 adaptor，减少主机端中间张量。
- GPU 内生成循环和 argmax，去掉逐 token hidden/logits 往返。
- 优化 Q8 KV 的实际 attention 路径：检查是否发生整段缓存反量化，评估对齐/分块。
- 按需 KV、模型常驻、token 级断点、双卡独立副本调度。
- 已实现独立 C++ HTTP、持久队列和有限重试，见 native-api.md。
- 质量门槛通过后再试混合 Q4/Q5 权重；不先引入 Q4 KV 或淘汰历史音频 KV。

## 当前限制

已实现原生 C++ 任务队列、HTTP 接口与 systemd worker；连续批处理、模型常驻与
长期生产 SLA 尚未验收，真实长录音精度仍需人工标注评测。
backend 使用进程级 allocator，单进程仅允许一个推理调用；多卡用独立进程。
每次 CLI 执行重新加载模型，benchmark 的 wall time 包含加载，engine time 不含模型加载。
上游 tokenizer 对部分 Unicode 分类仍为近似实现，生产热词/多语言输入需要专项测试。
