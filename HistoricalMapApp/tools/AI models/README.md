# 本地 AI 目录（Local AI folder）

这个文件夹存放 app 的**本地大模型运行时和全部模型文件**——完全离线，不出本机。

```
tools/AI models/
├── README.md          ← 本说明（git 只跟踪这一个文件）
├── OllamaSetup.exe    ← 安装包（脚本自动下载；也可手动放置）
├── Ollama/            ← Ollama 运行时（安装在项目内，卸载即删）
└── models/            ← 所有模型文件（OLLAMA_MODELS 指向这里，动辄几个GB）
```

> **重要**：整个目录在 `.gitignore` 里（README 除外）。**永远不要把安装包或模型提交进 git。**

## 一键安装 / 修复

两种方式，效果一样（幂等，随时重跑修复）：

- App 内：设置 → AI（本地AI）→ 勾选"使用本地模型" → **一键安装 / 修复本地AI**
- 命令行：

```powershell
powershell -ExecutionPolicy Bypass -File tools\setup_local_ai.ps1
# 指定别的默认模型：
powershell -ExecutionPolicy Bypass -File tools\setup_local_ai.ps1 -Model qwen2.5:7b
```

脚本会：自动下载安装包（如缺）→ 静默安装到本文件夹 → 启动服务 → 拉取模型 →
把 `assets/ai_config.json` 设为**默认使用本地模型**。装完重启 app 即生效。

## 添加其他模型

**方式一：在线拉取（推荐）** —— 模型自动落到本目录 `models/` 下：

```powershell
ollama pull qwen2.5:7b        # 中文强，需 ~16GB 内存
ollama pull llama3.2          # 通用 3B，小而快
ollama pull deepseek-r1:7b    # 推理型
```

**方式二：导入手头的 GGUF 文件** —— 把 `.gguf` 放进本文件夹，然后：

```powershell
# 在本文件夹里新建文本文件 Modelfile，内容一行：
#   FROM ./你的模型.gguf
ollama create my-model -f Modelfile
```

之后回到 app：**设置 → AI（本地AI）→ 刷新模型列表 → 点击想用的模型 → 保存**。
随时可以来回切换，不用重启。

## 卸载

```powershell
powershell -ExecutionPolicy Bypass -File tools\uninstall_local_ai.ps1
```

会停止服务、运行卸载器、删除运行时和全部模型、清掉环境变量、把 app 配置改回非本地。
安装包和本 README 会保留以便日后一键重装；想彻底清空直接删掉整个 `AI models` 文件夹。
