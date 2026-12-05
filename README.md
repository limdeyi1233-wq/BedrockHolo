# Lamium 投影（安卓版）

给 Minecraft 基岩版安卓用的结构投影模组，通过 [LeviLauncher 安卓版](https://github.com/LiteLDev/LeviLauncher-Android) 加载（原生 `.so` 模组，不是 Add-on，不用开实验玩法）。

思路来自 [Lamium](https://github.com/amatouhake/Lamium) 的“设计图”功能。本仓库是独立实现，没有复制 Lamium 的代码。

## 目前进度

**0.2.0（测试版）：尝试在世界里画出投影。**

- 模组菜单里设置结构文件、位置、旋转、镜像、分层；“把投影移到我脚下”一键放置
- 从游戏的 `LevelRendererPlayer` 读取相机（位置、朝向、视野），在世界里画出：
  - 结构的外框（青色）
  - 离你近的方块轮廓（只画外表面，分层模式下画整层）
  - 对齐测试：脚下方块的黄色框，用来检查画面对不对得上
- 相机数据的位置是运行时按数据特征找的，不依赖固定地址；找不到时可以“导出调试数据”发给开发者
- 屏幕右上角的结构预览（自动旋转）

**还没做：** 读取世界里的方块，标出缺少、放错、方向不对的方块，统计材料清单。

### 测试 0.2.0 时请反馈

1. 左上角第三行显示什么（例如“相机 +0x… 帧 …”或“没找到相机数据”）。
2. 打开游戏设置里的“显示坐标”，对比左上角的“相机 x, y, z”是否接近你的坐标（相机比脚高约 1.6 格）。
3. 黄色框是否正好框住脚下的方块；转动视角时是否跟着画面。
4. 对不齐时，试试菜单里的“FOV 按水平计算”和“前后翻转”，告诉我哪个组合对得上。
5. 点“导出调试数据”，把生成的文件发给我（路径会显示在屏幕上）。最好在两个不同位置各导出一次。

## 安装

1. 安装 LeviLauncher 安卓版，并用它装好基岩版（需要 Google Play 正版）。
2. 下载 `lamium-projection.levipack`（从 Actions 的构建产物或 Releases），在 LeviLauncher 里导入。
3. 启动游戏，打开模组菜单，找到“Lamium 投影”。

## 放结构文件

把 `.mcstructure` 文件放到模组文件夹下的 `data/schematics/`（可以建子文件夹）。具体路径在模组菜单的说明里，没有文件时屏幕上也会显示。放好后在菜单里点“重新扫描文件夹”。

`.mcstructure` 可以用游戏里的结构方块导出，也可以从网上下载。

## 自己编译

需要 Android NDK r27（r30 编译不过：preloader 用的 fmt 11.2 不兼容）、CMake 3.22+、Ninja、Python 3。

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
