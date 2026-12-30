# 流光蓝紫（LiuguangIME）

专为 Windows 打造的极简、纯净、完全离线的自主中文输入法（v0.1）。

## 核心特性
- **极简蓝紫流光 L 型 UI**：仅保留左侧 **`1.5px`** + 下边 **`1.0px`** 两条无缝相连的细线，色彩柔和连续流动（支持「蓝紫柔光」/「幻彩蓝紫」切换），右侧自然渐隐，无广告、无多余外框。
- **四角弹簧物理拖尾光标（Smear Cursor）**：Direct2D 60fps 硬件加速渲染，打字、删字、选词回跳、换行时自然拉伸并弹性回弹；系统模式下静止自动柔和淡出，与宿主软件原生光标无重影。
- **原生 Windows TSF + `Win + 空格`**：双进程解耦（极薄 `liuguang_tsf.dll` ~35KB + 独立后台 `liuguang_server.exe`），兼容记事本、VS Code、Edge、QQ、微信、Electron 应用等；支持开机静默自启与 TSF 按需自动拉起。
- **`librime 1.19.1` + 雾凇拼音（`rime-ice`）**：
  - 全拼整句、中英混输（`melt_eng`）、拆字反查（`radical_pinyin`）；
  - **实时常用词前置**：选过的词自动往前排并持久化记忆（`Ctrl + Delete` 可忘掉误选词）；
  - **上下文智能联想**：自动根据语境区分 **`吧/把`**、**`的/得/地`**、**`在/再`**、**`那/哪`**，并持续学习个人二元上下文习惯。
- **环境感知与游戏防卡顿**：
  - 按软件自动切换默认中/英文（VS Code / 终端等默认英文，微信 / QQ 等默认中文）；
  - 全屏 / 游戏自动保护（强制英文直通、禁用 `Shift` 误切、暂停光效层）；
  - **三层自动深浅色识别**：软件名单兜底 → `BitBlt` 25 点主背景众数 + 防抖滞回 → Win11 DWM 原生属性，支持托盘右键一键切换。

## 快捷键
| 快捷键 | 功能 |
| :--- | :--- |
| `Win + 空格` | 切换系统输入法 |
| `Shift` / `CapsLock` / `Ctrl + Space` | 切换中 / 英文（切时光标下短暂浮现 `中`/`EN` 提示） |
| `-` / `=` / `PageUp` / `PageDown` | 候选词翻页 |
| `1-5` / `Space` | 选词上屏 |
| `Ctrl + Delete` | 移除当前高亮词的个人词频/上下文记忆 |

## 构建与安装（Windows）
环境要求：Visual Studio 2022 C++ Build Tools（MSVC）、CMake 3.20+、Git。

```powershell
# 1. 拉取 librime 1.19.1 (Windows MSVC x64) 与雾凇拼音词库
powershell -ExecutionPolicy Bypass -File .\scripts\setup_deps.ps1

# 2. 编译 Release
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Config Release
```

安装、测试与卸载（双击项目根目录脚本即可）：
- **安装并开启开机自启**：`安装并启动流光蓝紫.bat`
- **独立交互测试窗**：`打开流光蓝紫测试窗.bat`
- **一键干净卸载**：`卸载流光蓝紫.bat`

## 目录结构
- `config/default_config.json`：软件名单、游戏名单、深浅色名单、快捷键、边框粗细与拖尾弹性参数
- `protocol/`：命名管道二进制 IPC 协议与 UI 状态快照
- `engine/`：`IImeEngine` 抽象接口、`RimeEngine`（含调频记忆与上下文联想）
- `server/`：后台总控服务（IPC 服务端、窗口/游戏/深浅色感知、Direct2D 渲染器、Smear Cursor、交互测试窗）
- `tsf/`：极薄 Windows TSF COM 外壳 DLL（含按需自动拉起后台）
- `scripts/`：依赖下载、编译、安装与卸载脚本
- `docs/ARCHITECTURE.md`：架构说明文档
