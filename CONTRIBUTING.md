# 参与鼠量 MouseMeter

鼠量的原则是「小、安静、诚实」：原生 Win32、无网络、无后台服务，只显示设备真实提供的电量；估算必须明确标注，不支持的设备明确显示未检测到，不猜数字。

## 反馈前

1. 使用最新 [Releases](../../releases) 或本页说明的构建方式。
2. 只截任务栏区域，遮盖设备名、账号名等个人信息。
3. 运行 `tools\MouseMeterDiag.exe > report.txt`；它是只读本地工具，无网络代码。贴报告前仍请检查内容。

## 设备兼容性规则

- 一个设备型号只有在本机看到真实百分比（最好还有充电状态/电压变化）才可列入「已验证」。
- 同协议的其他 PID 只能写「预期兼容 / 社区报告」，不能写已验证。
- Windows 公开的 PnP 电量回退是实验性，可能被同名的非鼠标设备误触发；只允许 class=Mouse 或名称含鼠标关键字，且 0–100 范围校验。
- 不添加宏、连点、广告、遥测、静默更新或静默安装。

## 开发

环境：Windows 10/11 x64、PowerShell、Zig 0.15.2；运行程序不需要 .NET 或 Python。

```powershell
./build.ps1 -Preview
./build.ps1
./install.ps1
```

预览构建支持 `--preview=normal|charging|low|full|single|mid|sleep|empty`、`--darkbar`、`--size=1024 --export=out.png`，只用于截图/视觉回归，**不得进入 Release**。发布构建不带 `PREVIEW_STATES`。

提交前请测试：正常、充电、低电量、休眠/未读取、浅色与深色任务栏、托盘开关不闪烁、Explorer 重启、副屏/不同 DPI（如能测试）、开机自启菜单、卸载脚本。请说明真实测过的范围。

## 代码地图

`src/main.cpp` 为单文件程序：ATK HID 协议 → PnP 只读回退 → 状态调度 → iOS 风格绘制 → 32×16 任务栏子窗与即时自绘信息卡（淡入淡出、自适应宽度）。实现可在 Release 下 `-Os -static -s` 编译；请避免引入依赖或常驻线程。
