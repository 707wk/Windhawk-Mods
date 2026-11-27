# Windhawk 本地 mod 源码

个人使用的 Windhawk 本地 mod 集合, 用 git 管理源码与变更历史.

## 目录关系

本目录同时是 Windhawk 的 mod 源码目录:

```
C:\ProgramData\Windhawk\ModsSource  ->  D:\My Documents\Windhawk Mods  (符号链接)
```

Windhawk 只扫描 `*.wh.cpp`, `.git` / `.gitignore` 等不会被当作 mod 加载.

## 跟踪范围

只跟踪 `local@` 前缀的本地 mod:

```gitignore
*.wh.cpp
!local@*.wh.cpp
```

其余 `*.wh.cpp` 是从 windhawk.net 安装的在线 mod 的本地副本, 不纳入版本管理.

## Mod 清单

| 文件 | 名称 | 版本 |
| --- | --- | --- |
| local@7zip-esc-to-close | 7-Zip: Esc 关闭窗口 | 1.0 |
| local@block-youdao-dict-downloads | 阻止有道词典创建 Downloads 文件夹 | 1.0 |
| local@desktop-icons-small | 桌面图标: 小图标 | 1.0 |
| local@explorer-details-better-file-sizes-custom-format | 资源管理器详细信息文件大小优化 | 1.5.19 |
| local@explorer-fixed-details-columns | 资源管理器固定详细信息列 | 1.1 |
| local@folder-open-cli | 命令行打开文件夹: 导流为新标签 | 1.0 |
| local@folder-shortcut-new-window | 文件夹快捷方式: 在新标签页打开 | 3.3 |
| local@hide-show-desktop-button | 隐藏任务栏"显示桌面"按钮 | 1.1 |
| local@lingma-auto-stop | Lingma 自动停止 | 1.1 |
| local@office-upgrade-plan-hide | Office 隐藏"升级计划"按钮文字 | 1.1 |
| local@onenote-hide-connected-bar | OneNote 自动关闭连接体验提示 | 1.2 |
| local@sanitize-save-dialog-filename | 保存对话框文件名清理 | 1.1 |
| local@taskbar-battery-left-of-clock | 任务栏电池电量(时钟左侧) | 1.3.8 |
| local@taskbar-small-running-indicator-w10 | 任务栏小运行指示器 (Windows 10) | 5.3.0 |

## 工作流

新增 mod:

1. Windhawk 里"创建新 mod", 保存后文件名自动带 `local@` 前缀
2. 编译并安装
3. `git add -A` 后 `git commit`

修改后生效:

```powershell
git add -A
git commit -m "mod 名: 改了什么"
```

提交只是存档, 要让新源码生效, 需在 Windhawk 中重新编译该 mod.

回滚:

```powershell
git log --oneline -- 'local@xxx.wh.cpp'
git checkout <commit> -- 'local@xxx.wh.cpp'
```

然后同样回 Windhawk 重新编译.

## 注意事项

- 行尾: `.gitattributes` 用 `* -text` 禁止转换, 避免 `core.autocrlf` 造成全文件假 diff
- 删除源码不会卸载已编译的 mod, 但会失去在 Windhawk 中编辑源码的能力
- Windhawk 安装版可能以管理员身份写入本目录; 遇到 git 权限错误时用管理员权限执行一次
- 本仓库只用于个人备份与回滚, 不含构建产物
