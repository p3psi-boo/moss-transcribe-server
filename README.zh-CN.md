# moss-transcribe-server

**面向 MOSS 转写与说话人分离的 C++ 服务端，提供持久任务队列和异步 HTTP API。**

[English](README.md) · [API](docs/native-api.md) · [部署运维](docs/service-operations.md) · [实测记录](docs/pascal-validation.md)

基于 [localai-org/moss-transcribe.cpp](https://github.com/localai-org/moss-transcribe.cpp)
与 [ggml](https://github.com/ggml-org/ggml)，使用
[OpenMOSS MOSS-Transcribe-Diarize](https://github.com/OpenMOSS/MOSS-Transcribe-Diarize)。
这是独立的下游项目，不是 OpenMOSS 官方服务。

## 已实现

- HTTP、SQLite 持久队列、worker、本地 CLI 全部使用 C++17。
- 上传完成、验证和持久化后返回任务 ID；通过轮询查询状态、下载结果。
- API 和 worker 独立进程，重启 API 不打断推理。
- 输入摘要、幂等提交、有限重试、进程锁、systemd 自动恢复。
- 长录音分块 prefill、tiled attention、KV 预算校验，保留完整录音上下文。
- TITAN Xp / Pascal 的 CUDA 12.6、sm_61 路径；默认 Q8 权重 + F16 KV。

运行时不依赖 Python、PyTorch、Redis 或 Celery。Python 3.11+ 仅用于测试驱动、
模型下载和 benchmark 工具。每个 worker 同时只运行一个推理子进程；
尚未实现模型常驻、连续 batching、自动多卡调度或流式 ASR。

## 锁定依赖的构建

```bash
nix build --no-update-lock-file .#moss-service
nix build --no-update-lock-file .#moss-transcribe-cpu
nix flake check --no-update-lock-file --print-build-logs
nix develop -c uv sync --locked --group convert
```

`flake.lock` 固定 C++ 工具链与系统库闭包，`uv.lock` 固定 Python 工具及工件哈希；
`cuda.lock.json` 固定 14 个 NVIDIA SDK Debian 包的版本和 SHA-256。
CUDA Nix 构建使用 `nix build .#moss-transcribe-cuda`，固定 sm_61 与兼容的宿主编译器。
依赖范围、升级流程和驱动边界见 [依赖锁定](docs/dependency-locking.md)。

## 手工 Ubuntu 无 GPU 测试

以下作为兼容性路径，通用 apt 包不等同于完整的 Nix 依赖闭包锁定。

```bash
git submodule update --init --recursive
sudo apt-get update
sudo apt-get install --no-install-recommends \
  build-essential cmake ninja-build libssl-dev libsqlite3-dev python3 curl jq

cmake -S service/native -B build-service \
  -DCMAKE_BUILD_TYPE=Release -DMOSS_SERVICE_TESTS=ON
cmake --build build-service --parallel 2
python3 tests/service/test_native.py
```

18 项集成测试使用真实 C++ 服务进程和 C++ 假推理程序，无需下载模型。
完整推理构建、模型获取及 HTTP 示例见 [英文 README](README.md)。

## 部署与兼容

已验证环境为 Ubuntu 24.04 / Linux / systemd，以及只暴露一张 NVIDIA GPU 的 Incus 容器。
公开项目名为 `moss-transcribe-server`，现有部署路径继续保留 `moss-longform`：

- `/opt/moss-longform`：程序、模型和不可变发布版本。
- `/var/lib/moss-longform`：SQLite 队列、音频、结果。
- `moss-api.service` / `moss-worker.service`：两个独立的 C++ 服务。
- 默认监听容器内 `127.0.0.1:18090`，任务接口使用 Bearer Token。

详细安装、升级、备份和回退见 [运维文档](docs/service-operations.md)。
部署脚本不注册 Consul、不开放宿主端口。对外接入由部署环境提供路由、访问控制和 TLS。

## 精度与性能

量化权重与量化 KV 分开评估。Q8 KV 的数值精度门禁仍未通过，因此不是默认配置。
不把 token 上限截断、无 EOS 或失败请求计入成功吞吐。

单张 TITAN Xp 上，30 分钟英文访谈约用 352.188 秒，约 36.8 分钟中文播客约用
272.421 秒；均为单请求测量，包含模型加载，不代表稳态 SLA 或人工真值精度。
可复现条件与限制见 [实测记录](docs/pascal-validation.md)。

代码继承 [MIT 许可证](LICENSE)，保留上游归属；模型权重和音频遵循各自条款。
详见 [NOTICE.md](NOTICE.md)。
