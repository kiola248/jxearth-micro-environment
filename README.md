# JXEARTH 微观环境渲染与数据可视化

Unreal Engine 5.5 课程项目个人工作整理 · 田园 / [kiola248](https://github.com/kiola248)

本仓库展示在既有 JXEARTH 工程上的读取修复、Beijing01 微观可视化联调与环境控制扩展。它是精选源码和实验成果归档，需结合原工程及合法获取的依赖使用。

## 实际效果

![白天、夜晚、雨天、雪天](docs/images/fig2_weather.png)

![云量与云高对比](docs/images/fig3_cloud.png)

![近地雾与环境光](docs/images/fig4_fog_light.png)

![大气散射参数对比](docs/images/fig5_atmosphere.png)

## 个人工作

- 宏观 NC 读取：实际变量和别名、单位、二维经纬度三角形插值、真实 UTC 时间、缺失值与有效零值；12 个垂直层按索引显示。
- 微观可视化联调：PM2.5 与 u/v/w 的共享数据时钟、体渲染、地面/深度遮挡、风场显示与叠加核验。
- 环境控制：白天、夜晚、雨天、雪天；积云、层云、层积云；云量、云底、降水强度、光照、近地雾与大气散射。
- 中文运行时面板：集中调节环境参数，保留数据播放操作。
- 时间同步：支持参考日期和起始时间、绝对 UTC 起点、时区、参考位置和正北角；关闭同步后保留环境时间。
- 验收与交付：实际截图、参数记录、NC 哈希核对、演示材料和个人技术报告。

## 关键技术

污染物使用三维纹理和光线步进累积透明度；风粒子使用原始速度分量及 RK2 中点法推进。显示短线段根据局部速度构造，并非完整历史轨迹。环境面板通过统一控制器更新天空、降水、雾和散射组件，并处理天空插件更新顺序。天气仅改变展示，不改写 NC 浓度和风场。

![微观污染物、风场及叠加](docs/images/fig1_micro.png)

![数据时间驱动环境时间](docs/images/fig6_time.png)

## 文档

- [个人技术报告](docs/个人技术报告_田园.docx)
- [最终 11 页汇报 PPT](docs/期末汇报_11页.pptx)
- [操作说明](Plugins/JxField_v1.2/Tests/BeijingEnvironment-使用说明.txt)
- [验收对应说明](Plugins/JxField_v1.2/Tests/BeijingEnvironment-4.6-Acceptance.txt)
- [依赖与集成说明](docs/INTEGRATION.md)
- [贡献与复用边界](docs/ATTRIBUTION.md)

## 验证与限制

历史读取测试记录为 ALL TESTS PASSED，隔离 UE 5.5.4 / DX12 / SM6 路径验证通过。环境组件、中文面板、云型与时间同步保有验收记录。宏观完整关卡验收与标准化性能测试尚需补充。北京经纬度及正北仍为参考配置，未完成真实地理配准。风线统一青色，不编码风速；云雾为展示参数，不等同于污染物物理量。

本次 GitHub 整理未重新运行 Unreal 全场景或性能测试，历史验收条件见报告及 docs/validation。
