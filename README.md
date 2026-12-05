# Lamium 投影（安卓版）

给 Minecraft 基岩版安卓用的结构投影模组，通过 [LeviLauncher 安卓版](https://github.com/LiteLDev/LeviLauncher-Android) 加载（原生 `.so` 模组，不是 Add-on，不用开实验玩法）。

思路来自 [Lamium](https://github.com/amatouhake/Lamium) 的“设计图”功能。本仓库是独立实现，没有复制 Lamium 的代码。

## 目前进度

**第 1 步（当前版本 0.1.0）：模组能加载、能读结构文件。**

- 能在 LeviLauncher 里加载，模组菜单里出现“Lamium 投影”
- 读取 `.mcstructure` 结构文件，显示尺寸和方块数
- 在菜单里设置位置、旋转、镜像、分层
- 屏幕右上角显示结构的 3D 预览（自动旋转），用来确认读取和投影计算正确

**还没做：在世界里画出投影。** 这需要从游戏里拿到相机位置和方块数据。安卓版游戏没有公开符号，要从 `libminecraftpe.so` 里逆向找到对应函数。这是下一步。

后续计划：

1. 第 2 步：拿到玩家/相机位置，在世界里画出结构的边框
2. 第 3 步：画出每个方块的投影（方框）
3. 第 4 步：读取世界里的方块，标出缺少、放错、方向不对的方块，统计材料清单

## 安装

1. 安装 LeviLauncher 安卓版，并用它装好基岩版（需要 Google Play 正版）。
2. 下载 `lamium-projection.levipack`（从 Actions 的构建产物或 Releases），在 LeviLauncher 里导入。
3. 启动游戏，打开模组菜单，找到“Lamium 投影”。

## 放结构文件

把 `.mcstructure` 文件放到模组文件夹下的 `data/schematics/`（可以建子文件夹）。具体路径在模组菜单的说明里，没有文件时屏幕上也会显示。放好后在菜单里点“重新扫描文件夹”。

`.mcstructure` 可以用游戏里的结构方块导出，也可以从网上下载。

## 自己编译

需要 Android NDK（r27 测试过）、CMake 3.22+、Ninja、Python 3。

```bash
tools/build.sh /path/to/android-ndk
```

产物在 `dist/lamium-projection.levipack`。

跑电脑上的单元测试（不需要 NDK）：

```bash
cmake -S . -B build-host -G Ninja && cmake --build build-host && ./build-host/lamium_tests
```

## 代码结构

| 路径 | 内容 |
| --- | --- |
| `src/nbt/` | 小端 NBT 读取（`.mcstructure` 的格式） |
| `src/schematic/McStructure.*` | 结构文件：尺寸、方块调色板、每格的方块 |
| `src/schematic/Placement.*` | 放置、旋转、镜像、分层，以及方块朝向状态的旋转 |
| `src/render/Projection.*` | 把 3D 线段投影到屏幕并裁剪 |
| `src/LamiumMod.cpp` | 模组入口：模组菜单、文件列表、屏幕绘制 |
| `tests/Tests.cpp` | 电脑上跑的单元测试 |

模组通过 LeviLauncher 的 [preloader-android](https://github.com/LiteLDev/preloader-android) 接口加载、注册菜单、绘制屏幕覆盖层。编译时会自动下载启动器所用的同一版本。

## 说明

这是非官方的社区项目，和 Mojang、Microsoft、LeviMC、Lamium 都没有关系。
