# 「流光蓝紫」技术架构说明

## 一、双进程解耦设计

1. **`liuguang_tsf.dll`（注入目标进程，极薄）**
   - 实现 `ITfTextInputProcessorEx` 与 `ITfKeyEventSink`。
   - 注册到 `GUID_TFCAT_TIP_KEYBOARD`，由 Windows 原生 `Win + 空格` 列表统一管理。
   - 不在目标软件内部做词库计算或动画渲染，最大程度降低崩溃和冲突风险。
   - 当收到 `GameGuardSync`（当前处于游戏或全屏独占窗口）时，所有按键直接放行。

2. **`liuguang_server.exe`（独立后台总控）**
   - **配置层 (`ConfigManager`)**：加载 `config/default_config.json`。
   - **感知层 (`AppWatcher`)**：基于 `GetForegroundWindow`、`QueryFullProcessImageNameW` 和 `SHQueryUserNotificationState` 实时判断当前软件与全屏游戏状态。
   - **引擎层 (`IImeEngine` / `RimeEngine`)**：动态加载 `rime.dll`，使用雾凇拼音（`rime_ice`）离线词库；未放置 `rime.dll` 时自动回退内置测试词库以便 UI 调试。
   - **UI 协议层 (`IUIRenderer`)**：引擎仅输出 `UiStateSnapshot` 结构体，与具体渲染技术彻底解耦。
   - **渲染层 (`D2DRenderer` + `SmearCursor`)**：使用 Direct2D 在鼠标穿透、不抢焦点的透明顶层窗口绘制：
     - 候选栏左侧（`1.5px`）+ 下边（`1.0px`）蓝紫流光细线；
     - 四角弹簧物理拖尾光标。

## 二、四角弹簧拖尾光标算法

`SmearCursor` 维护目标光标矩形的四个顶点 `tl / tr / bl / br`：
- 向右移动时，右侧两角为前锋（高刚度 `lead_stiffness`），左侧两角为尾随（低刚度 `trail_stiffness`）。
- 向左移动（退格、选词缩短回跳）时自动反转。
- 上下边施加轻微速度差（`skew`），形成顺滑的斜切光带并在静止后指数回弹为标准竖线。
- 帧率无关指数插值：`factor = 1 - exp(-rate * dt)`。

## 三、开发里程碑
- **M1**：工程骨架、配置、协议、核心类与工具链就绪
- **M2**：Direct2D 透明覆盖窗实机渲染流光 L 边框与四角弹簧光标
- **M3**：接入 `librime` + 雾凇拼音，打通软件自动切换与游戏防卡顿
- **M4**：完善 `liuguang_tsf.dll` 命名管道通信、注册表安装与多软件兼容实测
