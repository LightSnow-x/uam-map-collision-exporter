# UAM 地图碰撞导出工具

开源署名为 LightSnow。

这个 C++ 工具读取 UAM 已解包的 Unreal Cooked 关卡和资产，导出静态地图碰撞。输出采用 Worker 读取器兼容的 `UAMCOL1` 格式。共享网格保存一次，每个实例保留自己的世界变换。

## 能导出什么

| 数据 | 内容 |
| --- | --- |
| 静态网格 | `BodySetup` 中的 PhysX 三角网格、凸包和基本碰撞形状 |
| 地形和阻挡体积 | 地形高度场的三角网格和关卡里的静态 Brush 碰撞 |
| 实例 | 多实例网格、父组件变换、平移、旋转和缩放 |

静态网格和 Brush 按资源中的碰撞设置筛选 `Weapon` 阻挡。地形来自 Cooked 高度场。导出反映资源里的固定配置，门、载具和临时物体的运行时状态来自游戏场景。

## 准备资源

使用同一版本的已解包、已解密 Cooked 资源。把项目 `Content` 中的文件和子目录放在 `Game/` 下。用到的 `Engine/Content` 资源以同样方式放进 `Engine/`。每个 `.umap` 或 `.uasset` 和同名的 `.uexp` 放在一起，子目录保留原来的相对路径。

~~~text
Cooked/
  Game/
    Maps/
      Example/
        Example_Main.umap
        Example_Main.uexp
    Meshes/
      Wall.uasset
      Wall.uexp
  Engine/
~~~

关卡和资产头需要是标准 UE4 Cooked 格式。模型、子关卡和引擎引用都要来自同一份资源；导出范围由输入目录中可用的资产决定。

## 编译

需要 CMake 3.24 及以上和支持 C++20 的编译器。CMake 会使用已安装的 nlohmann/json 3.12.0，或下载同一版本。

~~~sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
~~~

单配置生成器把程序放在 `build/`。Visual Studio 等多配置生成器放在 `build/Release/`。Windows 的文件名是 `UamCollisionExport.exe`。

Android arm64 可以用 NDK 和 Ninja 构建。把下面的 `"$ANDROID_NDK_HOME"` 换成 NDK 安装路径也可以。

~~~sh
cmake -S . -B build/android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-23 -DANDROID_STL=c++_static
cmake --build build/android --target UamCollisionExport
~~~

## 怎么用

下面的命令使用已加入 `PATH` 的 `UamCollisionExport`。也可以直接写程序路径，例如 PowerShell 中的 `.\build\UamCollisionExport.exe`。

~~~sh
UamCollisionExport list Cooked
UamCollisionExport export Cooked /Game/Maps/Example/Example_Main example-collision
UamCollisionExport validate example-collision/scene.uamcol
~~~

默认使用国服碰撞配置。国际服加 `--global`。默认导出主关卡和同目录树下的静态子关卡，按世界合成规则跳过条件层和重复的远距层。只导出指定关卡时加 `--single-level`。

输出目录要使用新路径，父目录需要已存在。完整导出返回 `0`。导出仍有可用几何且有资源缺失或无法解析时，会写 `scene.partial.uamcol`，返回 `10`，原因记录在 `manifest.json`。

## 输出文件

| 文件 | 内容 |
| --- | --- |
| `scene.uamcol` | 共享网格、三角索引和实例变换 |
| `instances.json` | 实例与网格的对应关系，以及关卡、组件和资产来源 |
| `manifest.json` | 导出状态、选入的关卡、网格和实例数量、跳过的资源 |

碰撞文件使用 Unreal 原始坐标，Z 轴向上，单位为厘米。`validate` 会复读文件并检查布局、数量、索引和浮点值。二进制字段见 [文件格式](docs/uamcol.md)。

也可以用 CMake 的 `add_subdirectory` 加入现有项目并链接 `uam::collision_export`。导出接口在 [exporter.h](include/uam/exporter.h)，文件读取接口在 [collision_file.h](include/uam/collision_file.h)。源码采用 [MIT 许可证](LICENSE)。
