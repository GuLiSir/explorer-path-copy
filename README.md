# Explorer Path Copy

Explorer Path Copy 为 Windows 文件资源管理器添加「复制绝对路径」和「复制相对路径」两个右键命令。支持单选、多选以及文件和文件夹混选。选中多个项目时，每个路径占一行。

## 用法

- **复制绝对路径**将所选项目的完整路径直接写入剪贴板。
- **复制相对路径**会打开基准目录列表。列表从所有选中项目最近的共同上级目录开始，逐级列到盘符根目录。单击一行，所有选中项目都会按该行的基准计算相对路径并写入剪贴板。

例如，在 `D:\Projects\Demo\src` 中选中 `main.cs` 和 `utils.cs`，然后选择 `D:\Projects\Demo` 作为基准，剪贴板里的内容是：

```text
src\main.cs
src\utils.cs
```

所选项目没有共同上级目录时，例如分属不同盘符，仍可使用「复制绝对路径」。

## 从源码安装

已在 Windows 10 22H2 x64 上验证。编译需要 Windows 自带的 .NET Framework C# 编译器，以及 Visual Studio 或 Visual Studio Build Tools 中的 MSVC C++ 工具和 Windows SDK。

克隆仓库后，在 PowerShell 中进入项目目录并执行：

```powershell
.\Install.ps1
```

脚本为当前 Windows 用户安装菜单，无需管理员权限。安装文件位于 `%LOCALAPPDATA%\ExplorerPathCopy`。更新源码后，重新运行安装命令即可更新。

## 卸载

```powershell
.\Install.ps1 -Uninstall
```

卸载会移除右键菜单、COM 注册和主程序。资源管理器可能仍在使用桥接 DLL，DLL 文件会留在安装目录中。
