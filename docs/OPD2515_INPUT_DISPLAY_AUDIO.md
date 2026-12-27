# OPD2515 触控、显示与音频实验分支

此移植基于 Release 主线 4200d48。仅提交源码和测试。保留主线的休眠策略、面板恢复重试、麦克风统计和键盘布局逻辑。

| 范围 | 改动 | 真机复测重点 |
| --- | --- | --- |
| 触控 | 缩短弱信号拖尾，区分短按与持续触摸 | 四个方向的单击、文字选择、长按及多指拖动 |
| 控制中心 | 检查可编辑焦点和点按位置，按键内部优先，忽略缺失按下事件的移动和抬起 | 普通输入框、浏览器、终端、安全输入、快速双指交替 |
| 键盘大小 | 设置中按 5% 调整，范围 85% 到 130%，可重置 | 浮动、分离、停靠以及旋转后可用空间 |
| 显示 | 自动亮度按实际面板输出补偿，滤波后分步调光，亮灭屏渐变，首次有效画面前延迟交出启动控制台 | 暗室到强光、渐变途中手调、休眠唤醒、登录前黑屏时长 |
| 麦克风 | 输入源、增益与静音控制，按录音会话隔离旧数据，拒绝迟到的生产者提交 | 停止再录音、首帧、静音、手动 Siri |
| AudioReach | 模块事件解析、注册协议和计数，串口可查看 `rproc audioevents` | 未把检测器注册到运行中的音频图，原生语音唤醒仍未打通 |

早期本机版本曾确认手动 Siri 可以听到并回答。移植后的内核尚未真机启动。没有增加常驻语音监听。iPhone 直接蓝牙配对仍显示不支持，本分支没有蓝牙协议变更。启动控制台交接也不能保证系统进度条一定走完。

## 验证

在 macOS 仓库根目录执行以下命令。Gate C 的 macOS 部分会运行新增的回归用例。OTA 测试需要 OpenSSL 3。

```sh
bash tests/run_opd_experiments.sh
python3 scripts/preflight_audit.py --public --gate-c-only --no-cache
```

## 可选工具

这两个工具不会自动安装或开机运行。旋转工具显示短暂过渡并遵守系统减少动态效果设置，退出进程即可停止。

```sh
swiftc tools/tablet/OPDExperiments/RotationFade.swift -o /tmp/OPDRotationFade
/tmp/OPDRotationFade
```

音频工具不带参数时只查询状态。`test` 仅适用于默认输入是板载 Mic 的情况，会创建并选用聚合输入设备，修改系统默认输入。`restore` 在该设备仍被选中时切回板载 Mic，然后移除该聚合设备。该工具不录音。

```sh
clang -framework Foundation -framework CoreAudio tools/tablet/OPDExperiments/SiriMic.m -o /tmp/OPDSiriMic
/tmp/OPDSiriMic
# /tmp/OPDSiriMic test
# /tmp/OPDSiriMic restore
```
