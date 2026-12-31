# AudioRepeater 2.0.2

把一台 Windows 播放设备上的声音，同时复制到其他播放设备。耳机可以继续正常播放，采集卡、桌面音箱等各自接收同一份混音。无需虚拟声卡，也不用更改系统默认设备。

**[下载 Windows x64 便携版](https://github.com/sansenhoshi/AudioRepeater/releases/download/v2.0.2/AudioRepeater_2.0.2_windows-x64.zip)** · [校验文件](https://github.com/sansenhoshi/AudioRepeater/releases/download/v2.0.2/AudioRepeater_2.0.2_windows-x64.zip.sha256) · [发布说明](https://github.com/sansenhoshi/AudioRepeater/releases/tag/v2.0.2)

**[下载音画同步计时器与 OBS 偏移计算器](https://github.com/sansenhoshi/AudioRepeater/releases/download/v2.0.2/AudioRepeater_2.0.2_AV-Sync-Timer.html)** · [网页校验文件](https://github.com/sansenhoshi/AudioRepeater/releases/download/v2.0.2/AudioRepeater_2.0.2_AV-Sync-Timer.html.sha256)

适用于 Windows 10 1809 及以上或 Windows 11 的 x64 系统，实测环境为 Windows 11。便携包已包含 Qt、Windows 平台插件、FFmpeg 音频转换库及 Visual C++ 运行库。下载后完整解压，保留目录结构。GitHub 的 Source code 和 dependency-sources 附件用于获取源码，运行程序无需下载。

**2.0.2 的主程序未做 Authenticode 签名。** Windows 可能提示「未知发布者」。请从上方发布页下载并核对 SHA-256。哈希用于检查文件是否一致，无法认证发布者身份。[校验和签名说明](docs/Windows发布与签名.md)

![主窗口，使用模拟设备展示](docs/screenshots/main.png)

## 使用

1. 解压 Windows x64 便携包的完整目录，运行 `AudioRepeater.exe`。
2. 点击「声音来源」卡片选择正在使用的播放设备，例如游戏耳机。再点卡片或右侧箭头可以收起，按 Esc 取消选择。
3. 勾选一个或多个其他设备，检查各路音量，点击「开始转发」。

转发过程中可以增减目标、单独静音或调整各路音量。取消最后一路会停止转发。切换来源前先停止。设置中可切换「自适应」和「稳定」，新策略在下次开始转发时生效。主题支持浅色、深色和跟随系统，点「完成」保存。

启动后托盘图标常驻，可能位于任务栏的折叠区。最小化会继续转发，托盘不可用时会保留任务栏窗口。再次运行程序会唤回已有窗口。转发期间关闭窗口或从托盘退出时需要确认。退出重开后保留上次选择和音量，需手动开始转发。

**注意** 设备上的通话、通知和游戏声音可能同时被转发。程序不保存音频，不更改系统音量。请避免用其他音频软件把目标声音再次送回来源。蓝牙、电视和采集卡可能有额外的硬件延迟。

[来源菜单开合动图](docs/screenshots/source-menu.gif) · [深色来源菜单](docs/screenshots/source.png) · [转发设置](docs/screenshots/settings.png) · [使用与排障](resources/使用说明.txt) · [验证记录](docs/验证记录.md)

## 用采集机检查音画时差

下载上方独立的 HTML 文件，在发送端用新版 Chrome 或 Edge 打开。音视频已嵌入网页，可离线使用。让浏览器从来源设备播放，选择采集卡作为转发目标，点击「试听」后开始测试。按 F 切换全屏，空格暂停或继续，R 停止并归零。每轮 30 秒，默认循环。

1. 采集机只录目标音轨，记下录制时该音源的 OBS 同步偏移。每隔 2 秒计时区会切到白底并播放 60 ms 的短音。用录屏原始帧率在 Premiere Pro 中建序列，对比白底首帧和声音波形的起点，以录屏时间线为准。
2. 打开「PR 测量 · OBS 偏移」，选择帧、毫秒或秒。**声音晚填正数，声音早填负数。** 多次读数用逗号或空格分隔，网页取中位数。按帧输入时选择录屏帧率。
3. 填入录制时的 OBS 偏移，默认 0 ms。把建议值直接填入采集机的「混音器 → 高级音频设置 → 对应音源 → 同步偏移」，再录一段复测。网页只做计算，不会操作 OBS。

建议值等于原偏移减去实测时差，按整数毫秒显示。例如原偏移为 0，声音晚 0.117 秒，应填 **−117 ms**。如果已经填过 −117 ms，复测声音早 1 帧（60 fps），则改为 **−100 ms**。

要单独估算转发增加的时差，可保持录制设置、OBS 偏移和画面路径不变，关闭转发并让浏览器直接向采集卡播放。将这次读数填入「直连基线」。基线只用于比较，不改变 OBS 建议值。[网页源码](tools/音画同步计时器.html)

[原始参考片](tools/音画同步参考片_60fps.mov) 使用 60 fps 视频和 48 kHz 双声道 PCM，可单独导入 PR 核对。第一个标记在 1 秒处，即从 0 开始的第 60 帧和音频采样 48,000。素材内所有 15 个标记均已对齐，实际录屏仍会受到浏览器、显示刷新、设备时钟和采集链路影响。

## 构建 Windows x64 版本

在安装了 MSVC x64、Windows SDK、CMake、Ninja、Qt 6 和 FFmpeg 7 共享库的机器上，双击 [build-windows.cmd](build-windows.cmd)。脚本自动配置、构建、执行 CTest、部署、校验解压内容并运行启动自检，不安装依赖。

也可以从 PowerShell 调用，工具路径可换成自己的安装目录。

```powershell
.\build-windows.cmd
.\build-windows.cmd -Preset debug -NoPackage
.\build-windows.cmd -QtRoot D:\Env\Qt\6.11.1\msvc2022_64
```

脚本会识别 `QTDIR` 和 `Qt6_DIR`。Qt 安装不含 FFmpeg 动态库时，可传入 `-FFmpegBin <目录>`，其中需同时存在 x64 版本的 `avutil-59.dll` 和 `swresample-5.dll`。使用自带 FFmpeg 的 Qt 6.11.1 时，无需单独安装 FFmpeg 命令行工具。随包动态库的来源和许可证见 [NOTICE](resources/licenses/NOTICE.txt)，对应的 [Qt 和 FFmpeg 源码包](https://github.com/sansenhoshi/AudioRepeater/releases/download/v2.0.2/AudioRepeater_2.0.2_dependency-sources.zip) 单独提供。

- Windows 11 x64、MSVC 19.51、Windows SDK 10.0.26100、CMake 4.4、Ninja 1.12.1、Qt 6.11.1 MSVC x64 和 FFmpeg 7.1.3 是本次测试组合。
- IDE 可使用 [CMakePresets.json](CMakePresets.json) 中的 `release` 和 `debug`，使用外部 Qt 工具链路径。直接从构建目录调试时，需要把 Qt 的 `bin` 放入当前进程的 PATH。
- 成品位于 `dist/AudioRepeater_2.0.2_windows-x64/`，同层生成 ZIP 和 `.sha256`。构建目录中的测试工具不会进入便携包。
- 配置文件位于 `%LOCALAPPDATA%\AudioRepeater\settings.ini`。退出程序后改名即可恢复默认设置。配置中包含本地端点标识，排查问题建议使用设置页的脱敏诊断。

## 实现

- [会话与恢复](src/AudioEngine.cpp) 按端点 ID 维护单个回环和多个输出，用会话编号隔离过期的启动结果。
- [Windows 音频端点](src/audio/Wasapi.cpp) 使用 WASAPI 共享模式、事件唤醒和 MMCSS。设备事件触发重新枚举，目标断开时保留勾选，只重连原设备。
- [音频处理](src/audio/Pipeline.cpp) 每路使用独立队列，直通路径不对音频执行重采样。不同采样率或时钟发生持续偏移时使用 [libswresample](src/audio/Resampler.cpp)。各路以低延迟为先，不强制所有设备等待最慢的一路。
- [桌面端](src/MainWindow.cpp) 使用 Qt Widgets，自绘设备列表、主题下拉菜单和电平。电平只在窗口可见且转发开启时刷新。

[设计方案](docs/重构设计方案.md) · [音频引擎与验收](docs/音频引擎与验收.md) · [测试命令](docs/验证记录.md)
