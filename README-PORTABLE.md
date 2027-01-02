# uxplay-windows 便携版使用手册

本便携包基于 `uxplay-windows`（`1.72.1-3` 托盘外壳）+ 上游 `FDH2/UxPlay v1.73.7` + Apple 开源 `mDNSResponder-2881` 构建，内置 `Bonjour` 服务与原生 Win32 投屏窗口，无需额外安装外部程序。

---

## 一、首次部署与启动

1. **解压到固定目录**（建议路径不含空格，且不要放在临时目录），例如 `C:\Users\U\app\uxplay-windows\`。
2. **安装 Bonjour 服务**（首次使用必须以 **管理员身份** 打开 PowerShell）：

```powershell
cd C:\Users\U\app\uxplay-windows
# 推荐：手动启动模式（不随开机自启）
powershell -ExecutionPolicy Bypass -File .\install-bonjour.ps1 -ManualStart
```

> 若希望 `Bonjour Service` 随 Windows 开机自动运行，可去掉 `-ManualStart`。
> 脚本会自动审计目录权限、清理旧版残留服务、修复服务路径双引号，并将 `mDNSResponder.exe` 防火墙入站规则收紧为仅 `Private`（专用网络）。

3. **启动投屏托盘**：双击根目录的 `uxplay-windows.exe`，右下角系统托盘出现图标后即可在 iPhone/iPad 控制中心选择「屏幕镜像」连接。

---

## 二、Bonjour 服务快捷命令（管理员 PowerShell）

```powershell
cd C:\Users\U\app\uxplay-windows
```

| 用途 | 命令 |
|---|---|
| 安装服务（手动启动，推荐） | `powershell -ExecutionPolicy Bypass -File .\install-bonjour.ps1 -ManualStart` |
| 安装服务（开机自启） | `powershell -ExecutionPolicy Bypass -File .\install-bonjour.ps1` |
| 安装服务（允许公用网络防火墙） | `powershell -ExecutionPolicy Bypass -File .\install-bonjour.ps1 -ManualStart -AllowPublicFirewall` |
| 卸载服务与对应防火墙规则 | `powershell -ExecutionPolicy Bypass -File .\install-bonjour.ps1 -Uninstall` |
| 查看服务状态与启动类型 | `Get-Service "Bonjour Service" \| Format-Table Name, Status, StartType` |
| 手动启动服务 | `Start-Service "Bonjour Service"` |
| 手动停止服务 | `Stop-Service "Bonjour Service"` |

### 彻底卸载清理步骤

1. 若曾在托盘菜单勾选过 `Autostart with Windows`，先取消勾选。
2. 右键系统托盘图标 -> `Exit` 退出 `uxplay-windows.exe`。
3. 在管理员 PowerShell 中运行卸载命令：
   ```powershell
   cd C:\Users\U\app\uxplay-windows
   powershell -ExecutionPolicy Bypass -File .\install-bonjour.ps1 -Uninstall
   ```
4. 删除程序目录（如 `C:\Users\U\app\uxplay-windows`）及配置/日志目录 `%APPDATA%\uxplay-windows`。

---

## 三、投屏窗口快捷键与鼠标交互

在投屏画面窗口内支持以下原生交互（无需修改配置文件即可实时切换）：

| 操作 / 快捷键 | 功能说明 |
|---|---|
| `F11` / `Alt+Enter` / **左键双击画面** | 切换 **全屏沉浸式**（自动隐藏任务栏；全屏下鼠标静止 2.5 秒自动隐藏光标） |
| `Esc` | 退出全屏（窗口模式下不关闭窗口） |
| `B` | 切换 **无边框窗口**（无边框模式下 **左键按住画面任意位置拖动** 移动窗口，鼠标移至四边/四角可等比缩放） |
| `T` | 切换 **始终窗口置顶** |
| `Z` | 切换 **横屏全屏等比铺满**（默认开启：对 iPhone 13 等 19.5:9 横屏流等比放大至铺满 16:9 高度并居中裁左右黑边，不变形、消除 16:9 视频四面黑边；按 `Z` 可切回原流完整显示） |
| `R` | 重置当前方向窗口尺寸为当前屏幕工作区 82% 并居中 |
| **拖拽窗口边缘/角落** | 自动锁定画面宽高比，不产生黑边 |
| **鼠标滚轮** | 以当前窗口中心为基准等比缩放（每格 ±5%） |
| **鼠标右键** | 打开窗口菜单：全屏、无边框、始终置顶、横竖屏自动调整尺寸、**横屏自动全屏**、**横屏全屏等比铺满**、透明度（`100%` / `85%` / `70%` / `55%`）、重置尺寸、关闭窗口 |

> **横竖屏自动适配**：默认开启「横屏自动全屏」。手机切到横屏时自动进入全屏沉浸式，切回竖屏时自动退出全屏并恢复竖屏窗口尺寸；右键菜单可随时关闭 `Auto-Fullscreen on Landscape`（保留 82% 窗口缩放）。手动 `F11` / 双击全屏也会记忆各自逻辑，互不冲突。

---

## 四、启动参数配置（`arguments.txt`）

右键系统托盘图标 -> `Edit UxPlay Arguments`（文件位置 `%APPDATA%\uxplay-windows\arguments.txt`），写入一行参数保存后，点击托盘菜单 `Restart UxPlay` 生效。

### 本版窗口专用参数

| 参数 | 作用 |
|---|---|
| `-fs` | 启动后即进入全屏模式 |
| `-borderless` | 启动时默认无边框窗口 |
| `-ontop` | 启动时默认始终置顶 |
| `-noautoresize` | 禁用横竖屏切换时自动调整窗口尺寸 |
| `-noautofs` | 禁用横屏自动全屏，仅按屏幕工作区 82% 自动缩放窗口 |
| `-nofill` | 禁用横屏全屏等比铺满（保留原流 Fit 黑边） |

### 常用 UxPlay 参数

| 参数 | 作用 |
|---|---|
| `-pin` | 每次新设备投屏要求输入屏幕上显示的 4 位 PIN 码（防局域网误连，推荐） |
| `-n <名称>` | 自定义 AirPlay 设备显示名称（例：`-n MyPC`） |
| `-nh` | 不在设备名称后自动追加 `@主机名` |
| `-vs d3d11videosink` / `-vs d3d12videosink` | 指定 Direct3D 11 或 Direct3D 12 渲染器（默认 `autovideosink`） |
| `-nc` | 手机断开镜像后保留黑屏/最后一帧窗口，不自动关闭 |
| `-nohold` | 允许新设备直接抢占当前投屏连接 |
| `-s 1920x1080@60` | 向发送端请求指定分辨率与帧率（支持 `-h265` 开启 4K HEVC） |

### 推荐配置示例

```text
-pin -borderless -ontop
```

---

## 五、版本升级与故障排查

### 覆盖升级

1. 托盘右键 `Exit` 退出 `uxplay-windows.exe`。
2. 如更新了 `mDNSResponder.exe`，先在管理员 PowerShell 执行 `Stop-Service "Bonjour Service"`。
3. 解压新版本覆盖到原目录；若停过服务则执行 `Start-Service "Bonjour Service"`。
4. 重新启动 `uxplay-windows.exe`。

### 无法投屏 / 黑屏 / 旋转异常排查

1. **一键调试模式**：直接双击根目录的 **`debug-uxplay.bat`** 即可。
   - 脚本会自动停止后台托盘与残留 `uxplay.exe`、读取你的 `arguments.txt` 保持一致效果，在控制台实时输出的同时，将日志同步写入 `uxplay-windows.exe` 同目录下的 **`uxplay-debug-YYYYMMDD-HHMMSS-<6位随机盐>.log`** 文件。
   - 日志已内置隐私脱敏：自动屏蔽/替换设备名、主机名、用户名、局域网 IP、MAC 地址与 RTSP/plist 头部信息，可直接发送该 `.log` 文件用于排障。
2. **防火墙放行**：确保 Windows 网络类型为「专用网络（Private）」，且防火墙允许 `mDNSResponder.exe`（UDP 5353）与 `_internal\bin\uxplay.exe` 入站通信。
3. **查看托盘日志**：`%APPDATA%\uxplay-windows\uxplay-windows.log`。
