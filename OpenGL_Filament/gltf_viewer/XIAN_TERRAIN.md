# 西安 3D 地形（modelviewer_terrain.exe）

一个**离线**的"谷歌地球"最小内核：真实卫星影像铺在真实 DEM 高程上，太阳投影、
大气透视、可环绕可推拉。数据和 exe 都在本地，运行时不访问网络。

范围：**东经 108.2°–109.7°，北纬 33.7°–34.8°**（约 138 km × 122 km），
含西安城区、渭河、骊山、秦岭北麓（最高 3001 m）。

```
build\Release\modelviewer_terrain.exe
```

---

## 1. 操作

| 输入 | 作用 |
|------|------|
| 左键拖动 | 环绕旋转 |
| 右键拖动 | 平移 |
| 滚轮 | 推拉 |
| `R` | 回到起始机位 |
| `1` / `2` / `3` | 全景 / 西安城区 / 秦岭 |
| `H` | 开关太阳阴影 |
| `F` | 开关雾 |
| `ESC` | 退出 |

命令行（`--shot` 走离屏渲染，默认隐藏窗口，和 shadowlab 一致）：

```
modelviewer_terrain.exe --view all|city|qinling
                       --exag 1.0        # 垂直夸张 0.2..4
                       --fov 50
                       --sun-elev 35 --sun-azim 35 --sun 100000 --ambient 12000
                       --iso 160         # 低角度太阳时抬曝光
                       --eye x,y,z --target x,y,z
                       --no-shadows --no-fog
                       --data assets/xian/xian
                       --shot out.bmp [--shot-delay 1] [--size 1600x900] [--frames 3]
```

> 世界单位：**1 单位 = 10 米**。`--eye` / `--target` 的坐标也按这个单位给。
> 地形范围是 x ∈ [-6901, 6901]、z ∈ [-6082, 6082]、y ∈ [0, 268]（exag=1 时）。

---

## 2. 数据从哪来

两套公开瓦片，都不需要 key（2026-11 实测可用，均为 WGS-84 对齐）：

| 用途 | 源 | 缩放级别 | 瓦片数 |
|------|----|----------|--------|
| 高程 | `https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png` | z13 | 1085 |
| 影像 | `https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}` | z14 | 4278 |

Terrarium 编码：`高程(米) = R*256 + G + B/256 - 32768`。

生成工具是 `G:\data\xian\XianData.cs`（一个不依赖 GDAL 的小 C# 程序，
只用 `System.Drawing` + `HttpClient`）：

```powershell
# 编译（.NET Framework 自带 csc 即可）
& C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /optimize+ `
    /out:XianData.exe XianData.cs /r:System.Drawing.dll /r:System.Net.Http.dll

# 1) 下载瓦片
.\XianData.exe download elev 13 108.2 33.7 109.7 34.8
.\XianData.exe download img  14 108.2 33.7 109.7 34.8

# 2) 拼接 + 重采样到规则网格
.\XianData.exe stitch elev 13 108.2 33.7 109.7 34.8 G:\data\xian\out\xian 2048
.\XianData.exe stitch img  14 108.2 33.7 109.7 34.8 G:\data\xian\out\xian 8192
```

产物（再拷到 `assets/xian/`）：

| 文件 | 大小 | 说明 |
|------|------|------|
| `xian_height.r16` | 7.1 MB | 2048×1805，uint16 小端，`min..max` 线性映射到 0..65535 |
| `xian_ground.jpg` | 21.2 MB | 8192×7219 卫星影像（按实际米跨度算高度，不拉伸） |
| `xian_meta.json` | <1 KB | 经纬范围、高程 min/max、米跨度、采样间距 |

`stitch elev` 还会顺手输出 `xian_preview_hillshade.png`，用来肉眼验收
"秦岭 / 渭河 / 北山"的位置对不对。

> **换成别的地区**：只要改经纬度框和两个 z 级别，其余代码不用动。
> 框越大越该降 z（瓦片数按 4 倍增长）；采样间距建议 ≤ 100 m。

---

## 3. 实现要点（踩过的坑）

* **1 单位 = 10 米**。138 km 的框如果 1 单位 = 1 米，near/far 比值 6 万倍，
  深度缓冲会闪、相机距离十几万会让 float 精度发抖。缩 10 倍后一切正常，
  代价是 `shadowFarHint`、雾距离这些参数要按"单位"给。
* **网格切块**。2048×1805 有 370 万顶点，单块网格用 uint16 索引装不下
  （65536 上限）。按 240×240 四边形切块（每块 241² = 58081 顶点），共 72 块。
* **法线**来自 DEM 中央差分（不是切线空间法线贴图）。材质因此不要求切线，
  顶点只带 `TANGENTS`（四元数打包的顶点法线）+ `UV0`。
* **影像必须是 `SRGB8`**。JPEG 里存的是 sRGB 编码值；用 `RGB8` 会让
  Filament 当线性值用 —— 整块地发白、失去对比。这是本项目最"值钱"的一行注释。
* **雾要设 `cutOffDistance`**。默认 `+∞` 会把天空盒（在 1e19 处）也雾化，
  天空直接变成一块死灰；给个有限值（400 km）就豁免了。
* **天空盒只支持纯色或 cubemap**。试过自己烘 64²×6 的渐变 cubemap，实测
  采样总是拿到平均色（补 mip 链也没用），最后回退纯色。

---

## 4. 已知限制

* 影像是 **ESRI World Imagery**，个人/演示可用，商用需授权；要换成
  天地图需要自己注册 key（并改 URL 模板）。
* 没有 LOD / 四叉树：72 块全量常驻，远处靠纹理 mip 和雾掩盖。再大的范围
  必须做分块流式加载。
* 没有地形夸张以外的"数据层"（道路/地名/行政界），也没有 HUD。
* 影像与 DEM 都是 WGS-84；**不要**混用 Google/Bing 的影像（GCJ-02 偏移
  300–600 m，山体会错位）。
* 高程 67 m 采样，城区细节靠影像而不是几何；近地贴脸会看出网格面片。
