# UAM 地图碰撞导出

开源署名为 LightSnow。

从已解包、已解密的 UAM Cooked 地图资源导出静态碰撞。支持 PhysX 三角网格和基本碰撞形状、地形高度场、阻挡体积以及多实例网格。

## 下载

- [Android arm64](https://github.com/LightSnow-x/uam-map-collision-exporter/releases/download/v2.0.0/UamCollisionExport-android-arm64)
- [Windows x64](https://github.com/LightSnow-x/uam-map-collision-exporter/releases/download/v2.0.0/UamCollisionExport-windows-x64.zip)
- [已导出的地图碰撞模型](https://github.com/LightSnow-x/uam-map-collision-exporter/releases/download/v2.0.0/uam_model.zip)

Android 版最低为 API 23，运行前给文件加执行权限。Windows 版解压后运行同目录的 UamCollisionExport.exe。

## 怎么用

把项目 `Content` 里的文件放到 `Cooked/Game/`，把引用到的 `Engine/Content` 文件放到 `Cooked/Engine/`。保留原相对路径，同名的 `.umap` 或 `.uasset` 与 `.uexp` 放在一起。资源应来自同一版本。

~~~sh
UamCollisionExport list Cooked
UamCollisionExport export Cooked /Game/Maps/Example/Example_Main example-collision
UamCollisionExport validate example-collision/scene.uamcol
~~~

执行时使用下载的文件名或实际路径。默认按国服规则选择主关卡和静态子关卡。国际服加 `--global`，单独导出指定关卡加 `--single-level`。输出目录需使用新路径。

| 输出 | 内容 |
| --- | --- |
| `scene.uamcol` | 网格、三角索引和实例变换 |
| `instances.json` | 实例对应的网格、关卡和资产 |
| `manifest.json` | 导出状态、关卡列表、几何数量及失败详情 |

输入缺失且仍能导出几何时，工具写出 `scene.partial.uamcol` 并返回 `10`。完整导出返回 `0`。压缩包里的 9 张地图是 `UAMCOL2`，`validate` 支持两种格式。

`UAMCOL1` 使用小端序。文件依次是 64 字节头部、网格表和 64 字节一项的实例表。网格包含 `float32` XYZ 顶点及 `uint32` 索引。实例用行优先的 3×4 矩阵将共享网格放到 Unreal 世界坐标中，单位为厘米。

## 编译与接入

需要 CMake 3.24 和 C++20。构建时使用 nlohmann/json 3.12.0。

~~~sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
~~~

Android arm64 使用 NDK 和 Ninja。

~~~sh
cmake -S . -B build/android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-23 -DANDROID_STL=c++_static
cmake --build build/android
~~~

用 `add_subdirectory` 加入已有 CMake 项目并链接 `uam::collision_export`。导出接口见 [UamCollisionExport.h](include/UamCollisionExport.h)，读取接口见 [UamCollisionFile.h](include/UamCollisionFile.h)。源码采用 [MIT 许可证](LICENSE)。
