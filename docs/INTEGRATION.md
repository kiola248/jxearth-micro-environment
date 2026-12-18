# 依赖与集成

## 环境
- 原 JXEARTH 工程与 Beijing01 场景，Unreal Engine 5.5；历史验证为 UE 5.5.4 / DX12 / SM6。
- 原 JxField 插件、NetCDF C/C++ 库及其运行依赖。
- Niagara、ProceduralMeshComponent、UMG、SunPosition；执行脚本需 Python Editor Script Plugin。
- 原工程合法获取的 Ultra Dynamic Sky / Ultra Dynamic Weather 及相应资源。

## 集成步骤
1. 备份原工程，核对引擎和插件版本。
2. 按 Plugins/JxField_v1.2 的相对目录核对、合并源码和着色器；这是精选文件，不是完整可独立编译插件。
3. 保留原工程的 .uplugin、模块和第三方目录，参考所附 Build.cs 核对依赖。
4. 放回具有合法使用权限的 NC 数据；微观脚本默认读取 Saved/VspCache/foothill_pm25_openfoam.nc 及 Data/Beijing/beijing_pm25_openfoam.nc，按实际路径调整。
5. 构建并打开 Beijing01，先查看 setup_beijing_environment.py 与 verify_beijing_environment.py，再在编辑器内执行。安装脚本会备份并保存关卡，应在副本上验证。宏观材质缺失时参考 create_macro_nc_material.py。
6. 运行后按操作说明核对云、降水、雾、光照、散射及时间同步。

## 未上传内容
NC 数据、北京城市场景及关卡二进制、商业天气资源、第三方库、编译产物、缓存、日志全集、备份、工具安装包和演示视频未纳入本仓库。需要原工程及依赖才能复现，直接克隆不能独立运行。脚本中的工程相对路径和资源名称需与目标工程一致。
