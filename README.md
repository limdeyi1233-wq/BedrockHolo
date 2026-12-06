# BedrockHolo（安卓版）

给 Minecraft 基岩版安卓用的结构投影模组（以前叫“LitematicBE”“Lamium 投影”），通过 [LeviLauncher 安卓版](https://github.com/LiteLDev/LeviLauncher-Android) 加载（原生 `.so` 模组，不是 Add-on，不用开实验玩法）。

思路来自 [Lamium](https://github.com/amatouhake/Lamium) 的“设计图”功能。本仓库是独立实现，没有复制 Lamium 的代码。

## 功能（0.27.0）

模组菜单里按 5 类分页（旧版启动器显示成按同样顺序分组的列表）：

- **结构与位置**：选结构文件（基岩版 .mcstructure，Java 版 .litematic / .schem / .nbt）、重新扫描文件夹；热加载（新放进去的文件自动出现在列表里，正在用的文件改了自动重新读取）；一键移到脚下或手填坐标；旋转、镜像；锁定投影位置
- **分层**：全部 / 只显示一层 / 这一层及以下，上一层、下一层按钮
- **显示**
  - 缺的方块画成线框，或带材质的半透明方块（楼梯、台阶、门、铁轨、栅栏、植物等按真实形状）
  - 3D 绘制：用 OpenGL 直接画进游戏画面，有深度、不限数量；出错会自动关闭并提示
  - 放错的方块标红、方向/状态不对标橙、多余的方块标紫（可选）
  - 左上角信息面板、右上角结构预览、准星指向的方块、中文方块名
  - 材料清单：按潜影盒 / 组 / 个换算（告示牌 16 个一组，桶、床不叠加）；背包（含潜影盒里的东西）够了显示绿色，不够显示红色
- **建造**（只能在单人或本机开的世界里用）
  - 报错模式：放错方块时在屏幕中间提醒，并闪烁框出那一格
  - 自动拿方块：准星对着要放的格子时，把对应物品拿到手上；创造模式没有也会直接给
  - 打印机：自动放好身边缺的方块，方向按投影；生存模式消耗背包材料，创造模式不消耗；铁轨被游戏掰弯会自动改回
  - 水和岩浆用桶放（生存模式返还空桶）；含水方块会往方块里灌水；气泡柱倒水后由游戏生成
  - 一键粘贴整个投影（直接改世界，先备份存档）
- **路标**（0.17.0 起，从 Lamium 搬过来的第一批功能）
  - 在脚下加路标，可以改名、改颜色、移动、删除；世界里显示名字和距离，不在画面里时屏幕边上有箭头指着
  - 死亡点：死后自动在死亡位置加一个红色叉号的路标（单人或本机开的世界），走到附近自动删掉（可关）
  - 按世界分开保存在 `BedrockHolo/waypoints/`；下界、末地的路标只在对应维度显示
- **夜视**（0.19.0 起）：和夜视药水一样只把世界照亮（改的是游戏自己的光照数据），按钮和界面不变，强度可调。不给药水效果、不发给服务器，联机也能用
- **信息 HUD**（0.21.0 起）：坐标（知道维度时带维度）、下界/主世界换算、区块和子区块、朝向和角度、速度、准星对着的方块（名字、坐标、距离）、脚下的方块光和天空光、帧率、现实时间，每一行都能单独开关，可以放在左上、右上或左边中间。联机也能用
- **玩家辅助**（0.27.0 起，菜单「玩家辅助」）：替你按游戏自己的按键，联机也能用。**自动疾跑**：一直按住疾跑键，往前走就是疾跑；**防掉边**：站在方块边上时自动按住潜行，走不下去，提前量可调（需要第一人称视角）；**自动攻击**：按间隔自动点攻击，只在这次游戏里有效。打开菜单时会暂停
- **形状**（0.26.0 起，移植自 Lamium）：在世界里放参考形状——圆、圆柱、球、方块、圆锥、圆台、金字塔、椭球、穹顶、平面（可以是带边框的网格）。按方块算，画成半透明的面加方块网格线（也可以只画线），隔着地形也能看到。菜单「形状」里在脚下新建，改类型、半径、高度、朝向（竖直 / 东西躺 / 南北躺）、颜色，可以「跟着我走」。按世界分开保存，换维度只显示当前维度的。需要打开「3D 绘制材质方块」
- **区块边界**（0.25.0 起，和「红区亮显」材质包一样）：画在 48 格内的地面上——区块边上的每个整格方块描一圈反色细边（营火、半砖这类不满一格的不描），16×16×16 区段的棱角带一点蓝色；被地形挡住的地方不画。需要打开「3D 绘制材质方块」
- **红石能量显示**（0.23.0 起，0.24.0 改成和「红区亮显」材质包一样）：附近每根红石线上画一个白色小数字，就是它的能量等级（0–15），下面两条线中间是二进制（四格，左边是最高位），朝北正着读。可以只显示有能量的，范围可调；被方块挡住的不画。读的是方块状态，联机也能用。需要打开「3D 绘制材质方块」
- **自动补货**（0.18.0 起）：手里这一组方块用完（或者工具坏了），自动从背包拿同样的一组到手上（单人或本机开的世界，生存模式）
- **对齐与调试**：对齐测试、FOV 来源、调试信息、导出调试数据

## 安装

1. 安装 LeviLauncher 安卓版，并用它装好基岩版（需要 Google Play 正版）。
2. 下载安装包 **[bedrockholo-0.27.0.levipack](https://github.com/limdeyi1233-wq/BedrockHolo/raw/claude/dreamy-ritchie-jig1ds/download/bedrockholo-0.27.0.levipack)**（点链接直接下载；Releases 里也会有），在 LeviLauncher 里导入。
   仅支持 Minecraft 基岩版 1.26.66，安卓 64 位手机。
3. 启动游戏，打开模组菜单，找到“BedrockHolo”。

从旧版（LitematicBE 或“Lamium 投影”）升级：先别删旧版，导入新版后启动游戏，新版没有结构文件时会自动把旧文件夹里的结构文件、材质和设置复制过来（左上角会显示找到了什么）。确认结构文件都在之后，再在 LeviLauncher 里删掉旧版（两个一起运行会冲突，没删的话屏幕上会提醒）。删模组会连它文件夹里的结构文件一起删掉，最好另外备份一份。

## 放结构文件

把结构文件放到 `Android/media/org.levimc.launcher/BedrockHolo/schematics/`（可以建子文件夹）。具体路径在模组菜单的说明里，没有文件时屏幕上也会显示。放好后在菜单里点“重新扫描文件夹”。

这个文件夹在模组文件夹外面：在 LeviLauncher 里重新导入或更新模组时，模组文件夹会被整个换掉，放在外面的结构文件、材质和设置不受影响（0.15.0 及以前放在模组文件夹的 `data/` 里，更新时会被清掉）。

支持的格式：

| 格式 | 来源 |
| --- | --- |
| `.mcstructure` | 基岩版结构方块导出 |
| `.litematic` | Java 版 Litematica（投影模组） |
| `.schem`（以及新格式的 `.schematic`） | Java 版 WorldEdit、Axiom 等 |
| `.nbt` | Java 版结构方块保存的结构 |

Java 版的文件会自动换成基岩版的方块和朝向（含水方块、海带、海草会带上水）。基岩版没有的方块（比如其他模组的方块）会跳过，并在左上角列出来。1.12 及以前的旧版 `.schematic`（数字 ID）不支持。

方块对照表来自 [minecraft-data](https://github.com/PrismarineJS/minecraft-data)（MIT 许可，见 `third_party/minecraft-data/NOTICE.md`）。

## 自己编译

需要 Android NDK r27（r30 编译不过：preloader 用的 fmt 11.2 不兼容）、CMake 3.22+、Ninja、Python 3。

```bash
tools/build.sh /path/to/android-ndk
```

产物在 `dist/bedrockholo.levipack`。

跑电脑上的单元测试（不需要 NDK）：

```bash
cmake -S . -B build-host -G Ninja && cmake --build build-host && ./build-host/lamium_tests
```

## 代码结构

| 路径 | 内容 |
| --- | --- |
| `src/nbt/` | 小端 NBT 读取（`.mcstructure` 的格式） |
| `src/schematic/McStructure.*` | 结构文件：尺寸、方块调色板、每格的方块 |
| `src/schematic/JavaStructure.*` | Java 版结构文件（.litematic / .schem / .nbt）读取 |
| `src/schematic/JavaBlocks.*` | Java 版方块状态 → 基岩版方块（表由 `tools/gen_java_blocks.py` 生成） |
| `src/schematic/Placement.*` | 放置、旋转、镜像、分层，以及方块朝向状态的旋转 |
| `src/schematic/Verify.*` | 对比结构和世界：缺少、放错、方向不对、多余；液体和含水方块 |
| `src/schematic/Materials.*` | 材料清单、方块对应的物品、潜影盒 / 组换算 |
| `src/schematic/PaletteIndex.*` | 按名称和状态找到游戏里的方块 |
| `src/render/Projection.*` | 把 3D 线段投影到屏幕并裁剪 |
| `src/render/Shapes.*` | 方块的真实形状（台阶、楼梯、门、铁轨、植物……） |
| `src/game/CameraProbe.*` | 从游戏渲染器读取相机 |
| `src/game/BlockReader.*` | 在渲染线程读取世界里的方块（含第二层） |
| `src/game/ServerBridge.*` | 服务端：放方块、背包、打印机、粘贴、自动拿方块 |
| `src/game/GhostGL.*` | 用 OpenGL ES 把材质方块画进游戏画面 |
| `src/game/ItemNbt.*` | 读取潜影盒里的物品 |
| `src/game/Textures.*`、`src/assets/` | 原版和导入材质包的方块贴图（zip / mcpack / png） |
| `src/LamiumMod.cpp` | 模组入口：模组菜单、文件列表、屏幕绘制 |
| `tests/Tests.cpp` | 电脑上跑的单元测试 |

模组通过 LeviLauncher 的 [preloader-android](https://github.com/LiteLDev/preloader-android) 接口加载、注册菜单、绘制屏幕覆盖层。编译时会自动下载启动器所用的同一版本。

## 说明

这是非官方的社区项目，和 Mojang、Microsoft、LeviMC、Lamium、Litematica 都没有关系。
