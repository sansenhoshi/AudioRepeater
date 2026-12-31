# Windows 便携包与数字签名

## 下载后检查

使用软件只需下载 Windows x64 便携包。发布页另有两个独立附件，`AudioRepeater_2.0.2_AV-Sync-Timer.html` 可以直接在 Chrome 或 Edge 中打开，`AudioRepeater_2.0.2_dependency-sources.zip` 提供 Qt 与 FFmpeg 源码。三个文件都有同名的 `.sha256` 校验文件。

从 [GitHub Releases](https://github.com/sansenhoshi/AudioRepeater/releases) 下载 `AudioRepeater_2.0.2_windows-x64.zip` 和同名 `.sha256` 文件，在下载目录打开 PowerShell。

```powershell
$file = 'AudioRepeater_2.0.2_windows-x64.zip'
$expected = ((Get-Content -LiteralPath "$file.sha256" -Raw) -split '\s+')[0]
if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $expected) {
    throw '校验失败，请重新从项目发布页下载。'
}
Expand-Archive -LiteralPath $file -DestinationPath .\AudioRepeater
```

打开解压后的版本目录，运行 `AudioRepeater.exe`。保留整个目录，包括 `qt.conf`、`plugins/platforms/qwindows.dll` 和 DLL 文件。2.0.2 主程序未签名，Windows 可能显示未知发布者。SHA-256 能核对下载内容和发布页是否一致，不能代替发布者身份认证。

## 运行依赖

| 组件 | 便携包内容 |
| --- | --- |
| Qt 6.11.1 | Core、Gui、Widgets、Svg、Windows 平台插件、简体中文翻译 |
| FFmpeg 7.1.3 | `avutil-59.dll` 与 `swresample-5.dll`，用于转换和时钟校正 |
| Visual C++ x64 | `msvcp140.dll`、`msvcp140_1.dll`、`msvcp140_2.dll`、`vcruntime140.dll`、`vcruntime140_1.dll` |
| Windows | 依赖系统提供的 WASAPI、UCRT、图形组件和当前音频设备驱动。请保持系统正常更新。 |

应用无需额外安装 Qt、FFmpeg 或 Visual Studio。若提示缺少 DLL，请先确认是否解压了整个包及文件有无被隔离，避免从不明来源单独下载 DLL。需要重置设置时，退出程序后将 `%LOCALAPPDATA%\AudioRepeater\settings.ini` 改名即可。

## 构建与验证

执行 `build-windows.cmd` 构建 Release。脚本运行 CTest，在全新的暂存目录部署，核对文件清单、x64 架构和二进制导入表，压缩并重新解压，比对文件哈希。在只保留 Windows 系统 PATH 的子进程中执行 `--smoke-test`，检查 Qt 窗口渲染、FFmpeg 48 → 44.1 kHz 转换及实际加载的 DLL 路径。自检不启动音频转发，不写用户设置。该检查无法覆盖所有 Windows 版本和驱动组合。

本地配置、日志、调试符号、测试工具、证书和私钥均不进入运行包。使用其他 Qt 或 FFmpeg 版本发布前，按实际组件更新 `resources/licenses` 与配套源码归档。

## 给后续版本签名

公开分发时，可向受 Windows 信任的证书机构申请代码签名证书，按机构要求完成身份验证并使用其硬件令牌或托管密钥。也可以在符合地区和身份条件时使用 Microsoft Artifact Signing 的公开信任服务。自签证书只适合自己管理信任的测试环境。有效签名能验证发布者和文件完整性，SmartScreen 仍可能提示新文件缺少信誉。

本项目的可选入口适用于 Windows 当前用户「个人」证书库中、私钥可由 SignTool 访问的代码签名证书。硬件令牌需要先安装证书机构提供的驱动或密钥提供程序。纯云签名服务通常需要使用服务商的集成工具。

在安装了 Windows SDK 的开发电脑上，通过以下命令查看可用证书。证书指纹只用于选择证书。

```powershell
Get-ChildItem -Path Cert:\CurrentUser\My -CodeSigningCert |
    Where-Object { $_.HasPrivateKey -and $_.NotBefore -le (Get-Date) -and $_.NotAfter -gt (Get-Date) } |
    Select-Object Subject, Thumbprint, NotAfter
```

从仓库根目录执行以下命令。在本地填入证书指纹及证书机构提供的 RFC 3161 时间戳服务器地址。无需把私钥、PFX、PIN 或密码写进命令或仓库。

```powershell
$thumb = (Read-Host '代码签名证书指纹') -replace '\s',''
$tsa = Read-Host 'RFC 3161 时间戳 URL'
.\build-windows.cmd -SignThumbprint $thumb -TimestampUrl $tsa
```

脚本只对暂存目录内的 `AudioRepeater.exe` 签名，保留第三方 DLL 的原始字节。使用 SHA-256 文件摘要和 SHA-256 时间戳，打包前和解压后都执行 `signtool verify /pa /all /tw`。指定签名时，证书缺失、签名失败、时间戳缺失或校验失败会停止新包的生成。未传签名参数则生成未签名便携包。更改签名会改变哈希，发布新签名包请使用新版本号和新的校验文件。

- [Microsoft SignTool](https://learn.microsoft.com/windows/win32/seccrypto/signtool)
- [Microsoft Artifact Signing 的适用地区与开通步骤](https://learn.microsoft.com/azure/artifact-signing/quickstart)
- [SmartScreen 与签名信誉](https://learn.microsoft.com/azure/artifact-signing/faq)
- [Microsoft Visual C++ 运行库分发](https://learn.microsoft.com/cpp/windows/redistributing-visual-cpp-files)
