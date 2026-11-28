# 渐变跨层引用链分析（lunasvg 3.5.0）

场景：美术把「一套配色」写成一个渐变（下称 **pal**），再让多个渐变通过 `href` 引用它，各自改
`gradientTransform` 来改变照明方向。本文追踪在 **leaf（被 `fill`/`stroke` 引用的末端渐变）→ mid
（中间层）→ pal（配色层）** 这样一条链上，每个渐变坐标和整组色标分别取自哪一层，以及改动中间层后
末端图形实际画出的颜色。所有颜色都给出可复算的取样位置和实测值。

实测环境：本仓库源码直接构建（`lunasvg 3.5.0`），`Document::renderToBitmap(w,h,bg)`，`bg` 为
`0xRRGGBBAA`。下文「实测(x,y)=…」均为该模式下逐像素采样；透明背景记为 `0x00000000`。

---

## 0. 结论速览

| 项 | 取自哪一层 | 覆盖规则 |
|---|---|---|
| `x1 y1 x2 y2`（linear） | 从 **leaf 开始向外**遍历，第一个「声明了该属性」的 **linearGradient** | 逐属性独立；leaf 上的同名属性优先 |
| `cx cy r fx fy`（radial） | 同上，但只接受 **radialGradient** | `fx/fy` 缺省时回退到「cx/cy 的来源层」的 cx/cy |
| `gradientUnits` | 链上第一个声明它的渐变 | 不按元素类型过滤 |
| `gradientTransform` | 链上第一个声明它的渐变 | **只取最近一层，不在层间叠加** |
| `spreadMethod` | 链上第一个声明它的渐变 | 同上 |
| **整组色标 `<stop>`** | 链上**第一个含直接 `<stop>` 子节点**的渐变（整组取用，不逐条合并） | leaf 只要写了 1 个 stop，pal 的整组色标就**全部作废** |
| `stop-color` / `stop-opacity` | **只取 stop 自己的属性**（不继承）；`color` 走正常 CSS 继承 | 在渐变元素上写 `stop-color` 无效 |
| 百分比 / em 的解析基准 | **leaf 渐变**的 DOM 视口 / font-size | 不是 pal 所在位置的视口；`r` 用对角线 |

一句话：**坐标与「整组色标」都按「入口向外、最近者胜」解析；变换、单位、扩散方式都不叠加。**

链上的每一层都可能扮演三种角色，互不绑定：提供**坐标**（仅同类型的层）、提供**变换/单位/扩散**
（任意类型层）、提供**整组色标**（任意类型层，只要它有直接 `<stop>` 子节点）。三种角色按同一套
「入口向外」规则各自独立解析，所以「哪个层给坐标」与「哪个层给色标」可以由不同层承担；一个只写
`<stop>` 的中间层不会因此接管坐标，一个只写坐标的配色层也不会把坐标让给中间层。

---

## 1. 参考链是怎么构建的

入口是 `SVGPaintServer::applyPaint` → `SVGPaintElement::applyPaint`（虚函数，因此**画法由 leaf 的
类决定**，见第 2.5 节）。

`SVGLinearGradientElement::collectGradientAttributes()`（`source/svgpaintelement.cpp:82-114`）
和径向版本（`:210-244`）结构相同：

```cpp
std::set<const SVGGradientElement*> processedGradients;
const SVGGradientElement* current = this;
while(true) {
    current->collectGradientAttributes(attributes);   // 变换/单位/扩散/色标来源
    if(current->id() == ElementID::LinearGradient) {  // 只在同类元素上取坐标
        ... if(!attributes.hasX1() && element->hasAttribute(PropertyID::X1)) attributes.setX1(element); ...
    }
    auto targetElement = current->getTargetElement(document());
    if(!targetElement || !(target linearGradient || target radialGradient)) break;  // 链在此截断
    processedGradients.insert(current);
    current = static_cast<const SVGGradientElement*>(targetElement);
    if(processedGradients.count(current) > 0) break;  // 环检测
}
attributes.setDefaultValues(this);     // 谁都没给的，用 leaf 的构造默认值
```

要点：

1. `getTargetElement`（`source/svgelement.cpp:575-581`）只接受以 `#` 开头的片段标识，用
   `Document` 的 id 表查；查不到就返回 `nullptr`，链在**上一层**就停住。因此
   `href="other.svg#g"`、`href="g"` 等外部/相对写法都不会跨文档。`xlink:href` 与 `href` 映射到
   同一个 `PropertyID::Href`（`source/svgproperty.cpp:27`、`:57`），两者等价；同一元素上同时写两个
   时**文档中后写的那个生效**（实测 `xlink:href="#p2" href="#p1"` 用 p1；调换顺序则用 p2）。
2. 目标必须是 **linearGradient 或 radialGradient**，指向 pattern / stop / rect 等都会**截断**链
   （当前层自身的属性仍然有效）。
3. 环检测在「前进到下一个节点之后」做：`p→q→p` 会依次处理 p、q 后停在再次拿到 p 时，**每个节点
   恰好处理一次**，不会死循环（第 5 节）。
4. `setDefaultValues(this)` 的 `this` 是 **leaf**；所以「全链都没声明」的坐标，取该 **leaf 元素
   构造函数里的默认值**（`SVGLinearGradientElement` 构造：`x1=0%,y1=0%,x2=100%,y2=0%`；
   `SVGRadialGradientElement`：`cx=cy=r=50%`、`fx=fy=0`；`gradientUnits` 默认
   `objectBoundingBox`、`spreadMethod` 默认 `pad`）。
5. **id 重复时只有文档里第一个生效**：解析器用 `m_idCache.emplace(id, element)`
   （`source/svgelement.cpp:694-697`），`emplace` 不覆盖已有键。所以两条同 id 的渐变，`href` 只会
   命中先出现的那条。实测两个 `id="g"`（先黑→白、后红→蓝），`(0,10)=1`、`(99,10)=253`；把两者
   顺序对调则得到红→蓝。

`collectGradientAttributes`（`source/svgpaintelement.cpp:51-67`）负责非坐标属性：

```cpp
if(!attributes.hasGradientTransform() && hasAttribute(GradientTransform)) set...
if(!attributes.hasSpreadMethod()      && hasAttribute(SpreadMethod))      set...
if(!attributes.hasGradientUnits()     && hasAttribute(GradientUnits))     set...
if(!attributes.hasGradientContentElement()) {          // 只认直接子节点里的 <stop>
    for(const auto& child : children())
        if(child 是 Stop) { attributes.setGradientContentElement(this); break; }
}
```

「色标来源元素」一旦设定就不再变（`gradientContentElement`），所以是**整组**取用。

**注意**：`hasAttribute` 只看属性表，而 CSS 样式也会写进属性表（`setAttribute`），所以
`<style>stop{stop-color:…}</style>`、`style="stop-color:…"` 生效，且 CSS 声明的优先级高于表现属性
（实测表现属性红、样式表绿 → 绿）。但 `x1`、`x2`、`cx`、`gradientUnits`、`gradientTransform` 等
**不是 CSS 属性**（`csspropertyid` 表里没有），`style="x1:50%"` 或样式表里写 `gradientUnits` 都
**不会**生效（实测：`style='x1:50%;x2:100%'` 与默认 0–100% 等价）。

---

## 2. 逐属性来源与实测

以下用例统一：`<defs>` 中定义 `pal`/`mid`/`leaf`，图形为 `<rect fill="url(#leaf)">`。

### 2.1 坐标：逐属性、最近者胜

```xml
<linearGradient id="pal" x1="0%" x2="10%"> 黑→白 </linearGradient>
<linearGradient id="mid" href="#pal" x2="50%"/>
<linearGradient id="leaf" href="#mid"/>
```
- `x1`：pal 声明了 → **0%**
- `x2`：pal 0–10%，但 mid 也声明 → **mid 的 50%**（leaf 没声明，不参与）
- 实测（100×20，白底）：`(0,10)=2`、`(10)=53`、`(25)=130`、`(49)=252`、`(50)=254`、`(75)=254`、`(99)=254`
  → 渐变被压到左半，右半为 pad 区。

若 leaf 自己也写 `x2="80%"`，则 leaf 的 80% 覆盖 mid 的 50%：`(79)=253`、`(80)=254`。也就是说
**中间层的设置只对「没在自己身上覆盖」的 leaf 生效**。

### 2.2 `gradientUnits`：会重新解释所有继承来的坐标

`LengthContext`（`source/svgproperty.cpp:320-346`）：

```cpp
if(units == Percent) {
    if(m_units == UserSpaceOnUse) return value * viewportDimension(dir) / 100;
    return value / 100;                       // objectBoundingBox：视为 bbox 比例
}
if(units == Ex) return value * m_element->font_size() / 2;
if(units == Em) return value * m_element->font_size();
return value;                                  // px 等直接数值
```

pal 里写 `x1="50%" x2="100%"`，mid 只加 `gradientUnits="userSpaceOnUse"`：

- 实测（200×100，白底）：`(0,50)=红`、`(99,50)=红`、`(100,50)=(254,0,1)`、`(150,50)=(127,0,128)`、
  `(199,50)=(2,0,253)` → 百分比按 **200×100 视口**解析成 100–200px，而不是 bbox 的 50%–100%。

三个容易踩的点：

- 视口取的是 **leaf 渐变**从 DOM 上溯遇到的第一个 `<svg>` 祖先（`currentViewportSize()`，
  `source/svgelement.cpp:403-426`）：有 `viewBox` 用 viewBox 尺寸，否则用该 svg 的 width/height。
  因此「根有显式 width/height」时百分比按它解析（100/200/300/400px 画布、`x1=10%` 逐一验证：
  起点始终在宽度的 10%）。百分比解析在**用户空间**完成、再随整体缩放：把同一个 `width=200` 的
  文档渲染到 400px 宽位图时，ramp 起点从 20 设备像素移到 40 设备像素，仍是画布宽度的 10%。
  「根没有任何尺寸且无 viewBox」时回落到 **300×150**（实测 300 宽画布上 `x1=50%` 的渐变从 x=150
  起跳）。pal 放在另一个嵌套 `<svg>` 里不会改变解析基准（基准由 leaf 的位置决定）。
- `em/ex` 取的是 **leaf 渐变**沿 DOM 继承到的 `font_size`，与 pal 所在位置的字体无关（实测：
  pal 位于 `font-size="40"` 的嵌套 svg，leaf 位于 `font-size="10"` 的根下，`1em..2em` 解析为
  10–20px；200×40 上采样 `(10,20)=(243,0,12)`、`(19,20)=(13,0,242)`，20px 之后恒为末色）。
- `r` 的方向是 `Diagonal`：`userSpaceOnUse` 下百分比按 `sqrt(w²+h²)/√2` 解析（200×100 视口、
  `r="50%"` → 79.06px，实测离圆心 79px 处正好到末色）。

### 2.3 变换：**不叠加，只取最近一层**

`applyPaint` 中：

```cpp
auto gradientTransform = attributes.gradientTransform();      // 只来自一层
if(gradientUnits == objectBoundingBox)
    gradientTransform.postMultiply(Transform(bbox.w,0,0,bbox.h,bbox.x,bbox.y));
state->setLinearGradient(x1,y1,x2,y2,spreadMethod,gradientStops,gradientTransform);
```

`postMultiply(t)` 等价 `*this = t * *this`（`source/graphics.cpp:76-79`），所以最终矩阵为
`bbox · gradientTransform`：**gradientTransform 作用在 bbox 的 0–1 单位空间里，再乘 bbox 尺寸/
平移**。因此 `rotate(90 .5 .5)` 是绕单位正方形中心转（设备方向仍严格竖直，只是渐变总长变成 bbox
的高度），`translate(0.5 0)` 平移半个 bbox 宽，`scale(2)` 把渐变拉长一倍。

两点各向异性要注意：

- **非 90° 倍数的 `rotate` 会偏离名义角度**。渐变方向 = `bbox · R(θ) · (1,0)`；非正方形 bbox 上，
  `rotate(45)` 在 200×40 上的实际方向约 `atan(40/200)=11.3°`。实测等值线确实近似为斜率 −40/200 的
  直线：`(0,0)=0`、`(199,0)=129`、`(0,39)=125`、`(199,39)=254`（左下与右上同色）。需要严格 45° 时
  必须用 `userSpaceOnUse`。
- **径向默认在非正方形 bbox 上画成椭圆**：`bbox · 单位圆` 把半径拉成 `(w/2, h/2)`。实测 200×40 的
  默认径向：`(100,20)=(249,0,6)` 为最亮，`(0,20)=(2,0,253)`、`(50,20)=(129,0,126)`、
  `(100,0)=(7,0,248)`——水平半径 100、垂直半径 20。

另外，描边也使用图形的**填充 bbox**（`state.fillBoundingBox()`），不是描边 bbox：20px 粗描边的
rect 在 `y=10`（描边外侧）与 `y=30`（内侧）取到相同颜色（第 6.3 节）。

实测「只取最近一层」：

```xml
<linearGradient id="pal" gradientUnits="userSpaceOnUse" x1="0" x2="100" gradientTransform="translate(50 0)">…</linearGradient>
<linearGradient id="mid" href="#pal" gradientTransform="rotate(90)"/>
<linearGradient id="leaf" href="#mid"/>
```

- 去掉 mid 的变换：渐变沿 x 从 50 到 150，`(50,10)=1`、`(100,10)=128`、`(150,10)=254`。
- mid 有 `rotate(90)`：渐变异为沿 y（整行同色），**pal 的 translate 被完全丢弃**；以 200×40 采样，
  `y=0→1`、`y=10→26`、`y=20→52`、`y=30→77`（等价于把 pal 只写成 `x1=0,x2=100` 再 rotate(90)——
  i.e. 与「pal 的 translate 从未存在」的结果相同）。
- 若 leaf 再写 `scale(2)`，生效的是 leaf 的 `scale(2)`，mid 的 rotate 也被丢弃（渐变在 0–200px
  上展开：`(50)=64`、`(100)=128`）。
- `gradientTransform="bogus"` 的解析在 `plutovg_matrix_parse`（`plutovg/source/plutovg-matrix.c:166-231`）
  里首个无法识别的片段处就失败退出，此时矩阵里**已经应用了前面成功的片段**；整串开头就无效时留下的
  是 identity。identity 会「静默地抹掉」pal 上的有效变换：实测 pal 的 `translate(50 0)` 被抹掉，
  渐变回到 0–100px（`(0,10)=1`、`(50,10)=128`、`(100,10)=254`、`(150,10)=254`）。
  `"translate(100 0) bogus"` 这种前半有效、后半无效的串于是等价于 `"translate(100 0)"`（实测
  300×20 两处采样同值）。

### 2.4 `spreadMethod`：同样最近者胜

pal `x1=0% x2=25% spreadMethod="repeat"`，mid 加 `spreadMethod="pad"`：第二周期消失。实测
（100×20）`(0,10)=5`、`(12,10)=127`、`(25,10)=254`、`(37/50/62/75/99)=254`；不覆盖（保持 repeat）
时每个 25px 周期重新从黑到白：`(25)=4`、`(37)=127`、`(50)=4`、`(62)=126`、`(75)=4`、`(99)=248`。

### 2.5 类型不匹配：画法由 leaf 的类决定

`applyPaint` 是虚函数，`SVGLinearGradientElement::applyPaint` 调 `setLinearGradient`，
`SVGRadialGradientElement::applyPaint` 调 `setRadialGradient`。链上其它层的类型只影响「能否贡献
坐标」和「能否贡献色标」：

- **linear leaf → radial pal**：pal 的 `cx/cy/r` 被完全忽略（线性层只读 `x1..y2`），pal 的色标被
  使用，结果是**线性**渐变。实测 `pal cx=20% cy=50% r=30%`（红→蓝），末端 `(20,50)=(203,0,52)`、
  `(40)=(152,0,103)`、`(60)=(101,0,154)`、`(0)=(254,0,1)`、`(99)=(2,0,253)`：沿 x 线性，无径向迹象。
- **radial leaf → linear pal**：pal 的 `x1/x2` 被忽略，径向几何用 leaf 的构造函数默认
  `cx=cy=r=50%`，色标来自 pal。实测 100×100：`(50,50)=(252,0,3)`、`(100,50)/(0,50)/(50,0)/(50,99)≈(3,0,252)`。
- 类型不匹配不妨碍**其它属性**跨类型传递：linear leaf 写 `x1=10 x2=90`、径向 pal 写
  `gradientUnits="userSpaceOnUse"`（两者都无 stop，色标来自 pal），结果是 10–90px 的线性渐变
  （实测 `(25,10)=49`、`(50,10)=129`、`(75,10)=208`）。若把 pal 的 units 去掉（回到
  `objectBoundingBox`），同一组无单位数值被当作 bbox 比例 10 和 90，ramp 完全落在 bbox 之外，
  整条变黑（实测 `(0/25/50/75/99,10)=(0,0,0)`）。这说明「单位」和「坐标数值」是两个独立的来源，
  组合错了会得到语法合法但视觉错误的结果。

### 2.6 radial 的 `fx/fy` 回退

`source/svgpaintelement.h:166-167`：

```cpp
const SVGLength& fx() const { return m_fx ? m_fx->fx() : m_cx->cx(); }
const SVGLength& fy() const { return m_fy ? m_fy->fy() : m_cy->cy(); }
```

即 fx 缺省时，焦点 = **cx 的来源层**的 cx（Length 原值，最后用 leaf 的上下文解析），不是焦点层
自己的默认 0。

实测（径向，100×100，红→蓝）：
- pal `cx=20%`、全链不写 fx：`(20,50)=(252,0,3)`（最亮在 20）→ 焦点跟随 cx。
- mid 写 `fx=30%`：最亮移到 30，`(30,50)=(251,0,4)`，`(20,50)=(215,0,40)`。
- 只写 fx（pal `fx=20%`，任何层都没有 cx）：中心仍默认 50%，焦点在 20 → 不对称的径向。
- 直接径向 + `fx='banana'`（解析失败）：fx 保持构造默认 0，`(0,50)=(252,0,3)`、`(20,50)=(181,0,74)`
  → 焦点跑到 0（注意**属性存在但解析失败 ≠ 未声明**，此时不会再回退到 cx）。

---

## 3. 整组色标与 stop 的着色来源

### 3.1 整组替换

`buildGradientStops`（`source/svgpaintelement.cpp:116-131`）只遍历该元素的**直接子节点**，收集
`id()==Stop` 的项。因此：

- `gradientContentElement` = 链上第一个「至少有一个直接 `<stop>` 子节点」的渐变；
- 色标是**整组**替换，不按 offset 合并。

实测：
- leaf 自己写一个 stop `#00ff00`，mid/pal 各有两色 → 整个图形 `(0/50/99,10)=(0,255,0)`。
- mid 写两色红→蓝，pal 黑→白 → 红→蓝（`(0)=(254,0,1)`、`(50)=(127,0,128)`、`(99)=(2,0,253)`），
  pal 的色标未被使用。
- mid 没有直接 `<stop>` 子节点（例如只写 `href`、`<title>` 之类的未知元素会被解析器吞掉）时不算色标
  来源，色标仍来自 pal。
- `<g><stop/></g>` 这种嵌套写法**不被识别**，该层不算色标来源（第 6.1 节演示了它导致「整条不画」）。
- **色标来源层不会因此「接管」坐标**。pal `x1=50% x2=100%` 不写 stop，mid 只写 stop，leaf 只有
  `href` → 渐变仍用 pal 的 50%–100%（实测 `(0,10)/(49,10)=红`、`(50,10)=(253,0,2)`、
  `(75,10)=(125,0,130)`、`(99,10)=(3,0,252)`）。反过来，一个只写 stop 的层也不会把坐标「送给」别的
  层——坐标仍各自按同一套「入口向外」规则独立收集。

### 3.2 `stop-color`/`stop-opacity` **不继承**，`color` 继承

`SVGLayoutState` 的拷贝构造（`source/svglayoutstate.cpp:408-443`）复制了 fill/stroke/color/
fill_opacity 等字段，但**没有复制 `m_stop_color` / `m_stop_opacity`**；它们只在当前元素的属性分支里被
赋值（`:459`、`:471`）。而 `SVGStopElement::layoutElement` 直接取
`state.stop_color()`/`state.stop_opacity()`（`source/svgpaintelement.cpp:22-27`）。

结论：
- 在 `<linearGradient>`/`<defs>` 上写 `stop-color` **不会**传给 stop，stop 无该属性时一律 **黑色**、
  `stop-opacity` 一律 **1**。
- `stop-color="currentColor"` 通过 `color` 属性继承生效（`m_color(parent.color())` 有复制），来源是
  stop 的**物理祖先链**（root→defs→它所在的渐变），与引用它的 leaf 无关。
- 渐变元素上的 `opacity` 对色标无效（色标不会被当作图形渲染）。

实测（100×20）：
- `pal stop-color="#00ff00"`，两个 stop 都无属性 → 全黑 `(50,10)=(0,0,0)`。
- `pal stop-color="#00ff00" color="#00ff00"`，stop0 无属性、stop1 `stop-color="currentColor"`、stop2 白
  → `(0)=(0,2,0)`、`(25)=(0,130,0)`、`(50)=(2,255,2)`、`(75)=(129,255,129)`、`(99)=(252,255,252)`
  （绿色只出现在写了 `currentColor` 的 stop 上）。
- `defs color="#0000ff"` + stop `currentColor` → 蓝色；`defs stop-color="#00ff00"` + 无属性 stop →
  仍是黑色。
- `pal stop-opacity="0"`、stop 无属性 → 仍完全不透明。

> 这与 SVG 规范不同（规范中 `stop-color`/`stop-opacity` 是继承属性）。在本实现里它们只作用于声明
> 它们的那一个 `<stop>`。

**同一元素的属性还有顺序依赖**：属性存进的是 `std::forward_list`，插入用 `emplace_front`
（`source/svgelement.cpp:189-204`），所以 `element->attributes()` 的遍历顺序是**文档顺序的反序**；
`SVGLayoutState` 就按这个顺序逐条解析，`currentColor` 立即用当前已解析到的 `m_color` 求值。
例：文档里写 `color` 在前、`stop-color` 在后，遍历时先解析 `stop-color`，此时 `m_color` 还是继承来的
黑色，于是得到黑色；把两个属性在文档里对调，则先解析 `color="#ff0000"`，`stop-color` 得到红色。
实测前者 `(50,10)=(0,0,0)`、后者 `(50,10)=(255,0,0)`。

### 3.3 色标偏移

`SVGNumberPercentage::parse`（`source/svgproperty.cpp:385-400`）解析失败则保留默认 **0**；成功则
`clamp(0,1)`（`-20%`→0，`150%`→1）。随后 `plutovg_gradient_create`
（`plutovg/source/plutovg-paint.c:422-430`）再把每个 offset 单调整为**非递减**：
`max(前一个, clamp(原值))`。所以「乱序」不会报错，而是被压平。

实测（100×20，白底，红→蓝）：
- offset `1` 然后 `0`（红@1 在前、蓝@0 在后）→ blue 被压成 1，红占满整条渲染区间的起点：
  `(0,10)=(255,0,0)`、`(50)=(255,0,0)`、`(99)=(255,0,0)`。
- 两个 offset 都为 0（红、蓝）→ 表首是红，`t>0` 后全为蓝，形成硬切换；`x1=50%` 时左半 pad 采样
  表首 = **红**，右半 = **蓝**（实测 `(0,10)=红`、`(49,10)=红`、`(51,10)=蓝`、`(99,10)=蓝`）。
- `offset='abc'` → 0（与前一个 0 同值）；与 `0.5`、`1` 组合时，`x=0` 处起始颜色被压成红/绿混合
  （实测 `(0,10)=(253,2,0)`、`(10,10)=(202,53,0)`）。

上方「实测」均以像素中心采样，配合第 7 节的表模型可复算；若用行/列平均值会得到略有出入的数字
（例如按 0–1 幅度做平均会得到 127 而非 128）。

---

## 4. 改动中间层，末端图形如何变化

设 `leafA`、`leafB` 都 `href="#mid"`，`mid href="#pal"`。下表是各类改动的效果（实测值见图例）。

| 改动 mid 的什么 | 末端变化 | 实测/说明 |
|---|---|---|
| 加/删/改 `<stop>`（哪怕只加 1 个） | **整组色标被替换**，pal 配色对所有下游 leaf 全部失效 | mid 加一个绿 stop，pal 黑→白 → 全图 `(0,255,0)`；两色则整条被替换 |
| `href` 改指向别的渐变 | 整条上游换掉，坐标与色标同时变 | mid `href="#pal2"`（红→蓝）→ `(0,10)=(254,0,1)`、`(50,10)=(127,0,128)` |
| `x1/x2/y1/y2` 或 `cx/cy/r` | 只改被声明的那个坐标；未声明的继续从 pal 取 | 见 2.1 |
| `gradientUnits` | **重新解释所有来源坐标**（含从 pal 继承的百分比） | 见 2.2 |
| `gradientTransform` | **替换** pal 的变换，而非叠加；写坏值会变成 identity 抹掉 pal 的变换 | 见 2.3 |
| `spreadMethod` | 替换 pal 的扩散方式 | 见 2.4 |
| `stop-color` / `stop-opacity` / `opacity` | **无效果**（不继承给 stop，或色标不参与渲染） | 见 3.2 |
| 插入一层新的共享 mid（只声明属性、不写 stop） | 所有下游 leaf 同时改变；**但各 leaf 自己声明的同名属性仍优先** | 下面示例 |

「点开某一层看颜色」的正确直觉：末端像素只取决于**一条路径**上各角色的最终取值，而不是整棵引用
图。所以 mid 的改动只会通过它实际承担的角色影响下游：

- mid 承担**色标角色**（写了 stop）→ 下游全变，坐标不变；
- mid 承担**变换/单位/扩散角色** → 下游全变，色标不变；
- mid 承担**坐标角色** → 只有「自己没覆盖该坐标」的下游变。

「插入共享中间层」前后对比（pal `#101010→#f0f0f0`，两条 100×20 的 rect，采样 x=0/50/99）：

```
before: leafA->pal, leafB->pal           （没有 mid）
  行1 (0,10)=17  (50,10)=128  (99,10)=238
  行2 (0,30)=17  (50,30)=128  (99,30)=238
after : leafA->mid, leafB->mid；mid 只加 x2="50%"
  行1 (0,10)=18  (50,10)=239  (99,10)=239
  行2 (0,30)=18  (50,30)=239  (99,30)=239      // 两条 leaf 一起被压到左半并 pad
```

「用多个 leaf 改照明方向」的正确做法（pal 存配色，各 leaf 只改 `gradientTransform`）：

```xml
<linearGradient id="leafL" href="#pal" gradientTransform="rotate(90  0.5 0.5)"/>
<linearGradient id="leafR" href="#pal" gradientTransform="rotate(-90 0.5 0.5)"/>
```

实测 200×40（上/下各一条 200×20 的 rect，采样列 x=100）：上半（`rotate(90)`）`(100,3)=55` →
`(100,16)=200`（向下变亮）；下半（`rotate(-90)`）`(100,23)=200` → `(100,36)=55`（向下变暗）。
方向相反，色标始终来自 pal。这依赖「leaf 没有自己的 `<stop>`」——一旦某个 leaf 为了微调写了
stop，它就会丢掉整套 pal 配色。

---

## 5. 引用循环

链检测（第 1 节）保证：`p→q→p`、`p→q→r→p`、`p→p` 都**不会死循环**，且每个节点恰好处理一次。
但结果有两个性质：

1. **入口决定结果**。`gradientContentElement` 只在第一次遇到「有 stop 的节点」时设定。因此在环里
   两个节点都有 stop 时，**先被访问的（也就是 leaf 的直接 href）胜出**。
2. **坐标/单位等属性同样从入口向外收集**，环外的 pal 若不可达就不会被用上。

### 5.1 可复算的实测

统一条件：`<rect width="100" height="20">`，白底，采样行 `y=10`，stop 为红 `#ff0000` → 蓝
`#0000ff`；文中 `t` 是该像素在有效渐变区间里的归一化位置（默认区间 0–100%，写到 25% 时为
25–100%），可直接代入第 7 节的表模型。

**两节点环 `p→q→p`**（stop 在 p 或 q 都一样）：`t=0.005、0.505、0.995` →
`(0,10)=(254,0,1)`、`(50,10)=(127,0,128)`、`(99,10)=(2,0,253)`。把同一组 stop 从 p 挪到
q（`p href=#q` 无 stop、`q` 有 stop）结果**逐像素相同**——只要沿 `href` 顺序能碰到唯一的带
stop 节点，它就会成为整组色标的来源；坐标仍按入口向外逐属性收集。

**三节点环 `p→q→r→p`**，`x2=60%` 与色标都写在 r 上（链依次访问 p、q、r 后回到 p，检测到环停）：
`(0,10)=(253,0,2)`（t≈0.0083）、`(30,10)=(126,0,129)`（t≈0.5083）、`(60,10)=(1,0,254)`
（t≈1.008，被 pad）、`(99,10)=(1,0,254)`。

**自环 `p→q→p`，`x1=25%` 写在 p 上（p 也有 stop）**：`x1` 立即由 p 生效，左侧 25% 为 pad 区：
`(0,10)=(255,0,0)`、`(24,10)=(255,0,0)`、`(25,10)=(254,0,1)`（t≈0.0067）、
`(50,10)=(169,0,86)`（t≈0.34）、`(75,10)=(84,0,171)`（t≈0.673）、`(99,10)=(2,0,253)`（t≈0.993）。

**入口依赖**的直观例子（同一个环，两条 leaf 分别引用环上不同节点）：

```xml
<linearGradient id="p" href="#q"> 红→蓝 </linearGradient>   <!-- p 先有 stop -->
<linearGradient id="q" href="#p"> 绿→黄 </linearGradient>   <!-- q 也有 stop -->
<linearGradient id="leaf1" href="#p"/>
<linearGradient id="leaf2" href="#q"/>
```

实测（100×40）：上半（leaf1）`(0,10)=(254,0,1)`、`(99,10)=(2,0,253)`（红→蓝）；
下半（leaf2）`(0,30)=(1,255,0)`、`(99,30)=(253,255,0)`（绿→黄）。**同一个环，两条 leaf 颜色完全
不同**，取决于谁先被访问。

### 5.2 环 + 无有效色标

若环上没有任何 `<stop>`（其余层也无 stop），`buildGradientStops` 返回空，`applyPaint` 返回
`false` —— 图形**什么都不画**。见第 6 节；此时即使 `fill="url(#p) #00ff00"` 给了后备色也**不会**
使用。

复算：环上无 stop，`bg=0x0000FFFF`（蓝，不透明），`(50,10)` 实测 = `(0,0,255)`，即背景色原样。

---

## 6. 缺色标 / 无效引用 / 退化几何：实际画出的颜色

### 6.1 判断顺序（代码路径）

```cpp
// source/svgelement.cpp:583-589
bool SVGPaintServer::applyPaint(SVGRenderState& state) const {
    if(!isRenderable()) return false;
    if(m_element) return m_element->applyPaint(state, m_opacity);   // ① 有 paint 元素就只问它
    state->setColor(m_color.colorWithAlpha(m_opacity));             // ② 没有元素才用后备色
    return true;
}
```

`m_element` 由 `getPaintServer`（`:599-606`）经 `getPainter`（`:353-358`）得到：只有 id 解析到
**存在的 paint 元素**（渐变/图案）才会非空。

因此：

| 情况 | `m_element` | 结果 |
|---|---|---|
| id 不存在 / 目标不是 paint 元素 | 空 | 画**后备色**（若有）；无后备色则画 `transparent` → 不画 |
| 目标存在但 `applyPaint` 返回 false（无 stop） | 非空 | **不画**；后备色被忽略 |
| 目标存在、矩阵奇异 | 非空 | **不画**；后备色被忽略 |

（奇异矩阵的情况：`applyPaint` 仍返回 true 并设置了渐变，但 `plutovg_blend_gradient` 在
`plutovg_matrix_invert` 失败后 `return`，所以效果与「不画」相同。）

实测（100×40，不透明蓝底 `0x0000FFFF`，用 `#00ff00` 做后备色）：
- `fill="url(#nope) #00ff00"` → `(50,10)=(0,255,0)`（后备色生效）。
- `fill="url(#r) #00ff00"`，`#r` 是个 `<rect>` → 同样 `(0,255,0)`。
- `fill="url(#g) #00ff00"`，`#g` 是**没有 stop 的渐变** → `(50,10)=(0,0,255)`（蓝底，**不画**，后备色被忽略）。
- 环引用无 stop + 后备色 → 同上 `(0,0,255)`。
- stop 全在 `<g>` 里（不被识别）→ 同上 `(0,0,255)`。

> 这是与 SVG 规范的偏差：规范要求「paint server 无效时用后备色」。本实现只在「解析不到 paint
> 元素」时才用后备色。

### 6.2 单 stop / 零长度矢量 → 实心最末 stop

`applyPaint`（`source/svgpaintelement.cpp:145-149`、`:187-191`）：

```cpp
if(gradientStops.size() == 1 || (x1 == x2 && y1 == y2)) {
    const auto& lastStop = gradientStops.back();          // DOM 顺序的最后一个
    state->setColor(last.color.r, last.color.g, last.color.b, last.color.a);
    return true;
}
```

径向同理：`r == 0.f || gradientStops.size() == 1`。

实测：
- 单 stop `#ff8800`（offset 0.5）→ `(0/50/99,10)=(255,136,0)`（与 offset 无关）。
- `x1=x2=0`，stop 顺序红@1、蓝@0 → `(50,10)=(0,0,255)`（**DOM 最后一个**，不是 offset 最大者）。
- 由 mid 把 `x2` 设成 `"0%"`（与默认 `x1=0%` 重合）→ 实心白（最末 stop）。
- 径向 mid 设 `r="0"` → 实心最后 stop。

注：这里的「实心」**保留 stop 的 alpha**（`stop-opacity × fill/stroke-opacity`），全透明时等于不画。

### 6.3 几何退化 → 矩阵不可逆 → 整块不画

`objectBoundingBox` 下最终矩阵 = `bbox · gradientTransform`：先按 `gradientTransform`（在 0–1 的
单位空间里），再乘 bbox 的宽高与平移。若图形的 **fill bbox 某边为 0**（水平线段 height=0、竖直线段
width=0），这个矩阵**奇异**，`plutovg_blend_gradient` 中 `plutovg_matrix_invert` 失败后直接
`return`（`plutovg/source/plutovg-blend.c:1025`），什么也不画。

实测（100×40）：
- `<line y1=y2=20 stroke="url(#g) #00ff00" stroke-width="8">`，默认 `objectBoundingBox` →
  `(50,20)` = 背景绿 `(0,255,0)`，**线段不可见**（后备色被忽略，见 6.1），即使 stop 是红→白。
- 同一条线把 `gradientUnits` 改成 `userSpaceOnUse` → 正常显示 `(126,0,129)`。
- `<rect x=50 width=100>` 这种非退化 bbox 正常：渐变铺满 50–150（`(50,10)=1`、`(100,10)=128`、
  `(149,10)=253`、`(150,10)=254`）。
- `gradientTransform="scale(0)"` 也会让矩阵奇异 → 不画（实测 `(50,10)` = 背景蓝）。

### 6.4 空色标表的「实际颜色」汇总

| 情况 | `bg` | 采样 | 实测 |
|---|---|---|---|
| 渐变存在、无 stop、无后备色 | 绿 `0x00FF00FF` | (50,10) | `(0,255,0)`（显示背景） |
| 渐变存在、无 stop、有后备色 `#00ff00` | 蓝 `0x0000FFFF` | (50,10) | `(0,0,255)`（后备被忽略） |
| 环引用无 stop、有后备色 | 蓝 | (50,10) | `(0,0,255)` |
| id 不存在、有后备色 `#00ff00` | 蓝 | (50,10) | `(0,255,0)`（后备生效） |
| 目标非 paint 元素、有后备色 | 蓝 | (50,10) | `(0,255,0)` |
| 所有 stop `stop-opacity=0` | 透明 | (50,10) | `A=0`（画了，但全透明） |
| 零面积 bbox（水平线）+ objectBoundingBox | 绿 | (50,20) | `(0,255,0)`（不画） |

「显示背景」与「画背景色」在像素上不可区分；上表用不同背景色和不同后备色交叉验证过。

---

## 7. 可复算的取样模型

理解单像素颜色，需要三步：**求 t → 查 1024 色表 → source-over 到画布**。

### 7.1 求 t（像素中心 (x+0.5, y+0.5)，设备空间）

`fetch_linear_gradient`（`plutovg/source/plutovg-blend.c:199-235`）：

```
M = inverse(gradientMatrix · canvasCurrentTransform)
(rx, ry) = M · (x+0.5, y+0.5)
t = ((rx,ry) - P1) · (P2 - P1) / |P2 - P1|²
```

`gradientMatrix` 对 `objectBoundingBox` 是 `bbox · gradientTransform`，对 `userSpaceOnUse` 就是
`gradientTransform`。`canvasCurrentTransform` 是图形所在位置的累计变换，所以 `<g transform>`
会同时移动图形与渐变（实测一致）。

径向（`:237-297`）：令 `d = (rx,ry) - F`（`F=(fx,fy)`）、`C=(cx,cy)`、`dr = R - Fr`，
`a = dr² - |C-F|²`，`b = 2·(dr·Fr + d·(C-F))`，则

```
det = (b² - 4a·(Fr² - |d|²)) / (4a²)
t   = sqrt(det) - b/(2a)
```

当 `a < 0`（焦点在圆外）或 `Fr ≠ 0` 时走 `extended` 分支：`det < 0` 或
`Fr + dr·t < 0` 的像素被写成 **0（完全透明）**，这就是「焦点在圆外时出现透明孔洞」的来源。
`fr=0` 且焦点在圆内时上式退化为常见的 `t = (|d| + … )`，实用近似 `t ≈ |p - F| / R`。

### 7.2 查表

- 表长 `COLOR_TABLE_SIZE = 1024`（`plutovg-blend.c:7`）。
- 索引（线性）：`idx = (int(t·1023·256) + 128) >> 8`；pad 下截断到 `[0,1023]`，repeat 取模 1024，
  reflect 在 0–2047 上折返（`:164-198`）。
- 表构建（`:1016-1075`）：
  1. 首项 = 第一个 stop 的（预乘）颜色；`fpos` 从 `1.5/1024` 起，按 `1/1024` 递增。
  2. 每段用 `dist = (uint32)(255·frac)` 做 8 位插值 `INTERPOLATE_PIXEL_255`。
  3. `fpos ≥ 最后 offset` 之后，用**最后 stop 颜色原样填满**。
  4. offset 先经 `max(prev, clamp)` 变非递减（`plutovg-paint.c:422-430`）。

可复算的近似：对「两 stop、offset 0 与 1」的简单渐变，`table[i]` 的分数约为
`(i+0.5)/1024`，8 位值约 `floor(255·(i+0.5)/1024)` 经 8 位插值取整。因此：

- 图形左端像素 t≈0.005 → idx≈5 → 值≈1（**不是 0**）；
- 右端 `t=0.995` → idx≈1018 → 值≈253；
- **pad 远端** idx=1023，若最后 stop offset==1，该格是插值循环写入的最后一个样本
  （`fpos≈1023.5/1024`，dist=254），值≈**254（不是 255）**；若最后 offset<1，尾部整体填充为
  最后 stop 的原色（白色为 255，蓝色 `#0000ff` 则是 `(0,0,255)`）。实测三 stop（红@0、绿@0.3、
  蓝@0.7）：`x=70/85/99` 全为 `(0,0,255)`，而 `x=69`（t≈0.695，仍在 ramp 内）是 `(0,4,251)`。

`INTERPOLATE_PIXEL_255` 的 `dist/idist` 是 8 位整数（`dist=(uint32)(255*t)`、`idist=255-dist`），
所以两 stop 表项的**中间点**会损失一点点：黑→白时 `table[517]` 的红通道是 128（不是 128.5 舍入后的
129）。这一点与实测一致（x=50 → 128）。

实测（黑→白，100px 宽，白底）：`x=0→1`、`25→65`、`50→128`、`75→192`、`99→253`。
把渐变压短（`x2=50%`，200px 宽）后，`x=0→1`、`50→128`、`x=100→254`、`150→254`、`199→254` —— 即
ramp 之外的像素取 idx=1023 的 254。若把最后 stop 的 offset 设为 `0.5`（ramp 仍是 0–100%），则
`x=50..99` 全为 **255**（尾部整体填充最后 stop 的原色）。

### 7.3 合成

`composition_source_over`（`plutovg-blend.c:485-502`）：`A==255` 时直接覆盖，否则
`dest = src + BYTE_MUL(dest, 255-A)`（`BYTE_MUL` 带 `+0x800080` 的 8 位四舍五入）。所以不透明
渐变叠加在不透明背景上时，像素就是表中的颜色（预乘后 alpha=255）。

复算脚本（已用独立实现核对，和下面所有实测值逐项一致）：

```python
# 表构建 + 查表 + 覆盖（与仓库内 plutovg 源码一致）
def interp(x,a,y,b):
    t=((x&0xff00ff)*a+(y&0xff00ff)*b); t=(t+((t>>8)&0xff00ff)+0x800080)>>8; t&=0xff00ff
    u=((x>>8)&0xff00ff)*a+((y>>8)&0xff00ff)*b; u=(u+((u>>8)&0xff00ff)+0x800080)&0xff00ff00
    return u|t
# idx = (int(t*1023*256)+128)>>8, pad→[0,1023]
```

例：黑→白，x=50，`t=(50+0.5)/100=0.505`，`idx=517`，`table[517]` 的分数
`(517+0.5)/1024=0.50537` → `dist=(uint32)(255*0.50537)=128`，红通道 128（实测 128）。

---

## 8. 复现方式

在仓库根目录：

```sh
cmake -S . -B /tmp/lsv -DCMAKE_BUILD_TYPE=Release && cmake --build /tmp/lsv -j
c++ -std=c++17 -O1 -I include probe.cpp /tmp/lsv/liblunasvg.a /tmp/lsv/plutovg/libplutovg.a -o probe
```

`probe.cpp` 的最小骨架（README 的 `svg2png` 只输出 PNG，不便于抽样，故直接读写位图）：

```cpp
#include <lunasvg.h>
#include <cstdio>
int main() {
    auto doc = lunasvg::Document::loadFromData(
        "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='20'>"
        "<defs><linearGradient id='pal'><stop offset='0' stop-color='#000000'/>"
        "<stop offset='1' stop-color='#ffffff'/></linearGradient>"
        "<linearGradient id='leaf' href='#pal'/></defs>"
        "<rect width='100' height='20' fill='url(#leaf)'/></svg>");
    auto bmp = doc->renderToBitmap(100, 20, 0xFFFFFFFF);   // 0xRRGGBBAA
    for (int x : {0,25,50,75,99}) {
        uint32_t p = *reinterpret_cast<const uint32_t*>(bmp.data() + 10*bmp.stride() + x*4);
        printf("(%3d,10) A=%u R=%u G=%u B=%u\n", x, (p>>24)&255, (p>>16)&255, (p>>8)&255, p&255);
    }
}
```

输出（与第 2.1 节一致）：`(0)=1, (25)=65, (50)=128, (75)=192, (99)=253`。

---

## 9. 给美术工作流的结论与建议

1. **配色只放在 pal，且中间层绝不写 `<stop>`**。中间层只要出现 1 个 stop，整组配色就被替换，所有
   下游 leaf 一起变色（第 3.1、4 节）。
2. **照明方向写在每个 leaf 的 `gradientTransform`**。变换只取最近一层、不叠加；leaf 写了自己的
   变换，mid 的变换对它就是死代码。想让「共享中间层」统一方向、个别 leaf 例外，就接受「例外 leaf
   自动脱离共享方向」。
3. **想一次改一批，就改所有 leaf 都指向的同一中间层的属性**（units/坐标/spread/transform）；想只改
   一个，就在那个 leaf 上覆盖同名属性。注意 leaf 的覆盖会让该 leaf 忽略中间层对应的设置。
4. **不要在环里放配色**。环不会崩溃，但两个带 stop 的环节点会让颜色取决于「哪个 leaf 先引用到
   它」，同一个环可能给两条 leaf 两种颜色（第 5 节）。
5. **不要依赖 `url() #color` 后备色来兜底「渐变没 stop」**：本实现只在 id 解析不到 paint 元素时
   才用后备色；渐变存在但无 stop 时直接不画（第 6.1 节）。
6. **零面积 bbox 时改用 `userSpaceOnUse`**。水平/竖直线这类 bbox 有一边为 0，在
   `objectBoundingBox` 下矩阵奇异，整个图形不可见（第 6.3 节）。另外 `objectBoundingBox` 用的是
   图形的**填充 bbox**（描边不算进去），粗描边落在 bbox 外的部分会被 pad 成两端颜色；文本用自身
   排版 bbox。
7. **非正方形 bbox 上 `rotate(90)` 是准确的 90°，但 `rotate(45)` 之类会被 bbox 拉偏成约 11°**
   （`bbox · R(θ)` 各向异性）；径向默认也会被拉成椭圆。需要严格角度/正圆时用 `userSpaceOnUse`
   + 绝对坐标（第 2.3 节）。
8. **`stop-color`/`stop-opacity` 必须写在 `<stop>` 上**（不继承）。要统一颜色可用
   `stop-color="currentColor"` 配合祖先 `color`，或逐 stop 复制（第 3.2 节）。
9. **`style`/CSS 只能设 CSS 属性**：`x1`、`x2`、`cx`、`gradientUnits`、`gradientTransform` 等表现
   属性无法通过 CSS 设置。
10. **颜色量化是可预期的**：渐变两端常为 1 和 253/254，不是 0/255；这是 1024 色表 + 8 位插值的
    结果，不是配色写错（第 7 节）。

---

### 附：源码索引

| 主题 | 位置 |
|---|---|
| 渐变构造默认值 | `source/svgpaintelement.cpp:39-49`、`:163-176` |
| 非坐标属性收集 | `source/svgpaintelement.cpp:51-67` |
| 线性/径向链遍历 + 环检测 | `source/svgpaintelement.cpp:82-114`、`:210-244` |
| 坐标绘制、退化短路、bbox 变换 | `source/svgpaintelement.cpp:133-161`、`:178-208` |
| 色标收集（直接子节点） | `source/svgpaintelement.cpp:116-131` |
| stop 的 `stop-color`/`stop-opacity` | `source/svgpaintelement.cpp:22-37` |
| 属性来源指针 / `fx` 回退 | `source/svgpaintelement.h:48-79`、`:102-134`、`:159-194` |
| `href` 解析、paint server、viewport | `source/svgelement.cpp:575-589`、`:599-606`、`:403-426` |
| id 表（重复 id 先者胜） | `source/svgelement.cpp:694-697` |
| 属性顺序（`m_attributes.emplace_front`） | `source/svgelement.cpp:189-204` |
| 长度/百分比/em | `source/svgproperty.cpp:320-346` |
| offset 解析（失败→0） | `source/svgproperty.cpp:385-400` |
| `stop-color` 不继承（拷贝构造缺项） | `source/svglayoutstate.cpp:408-471` |
| 图形只在 `applyPaint` 为真时填充 | `source/svggeometryelement.cpp:141-166` |
| 文本走同一 paint 管线 | `source/svgtextelement.cpp:459-460`、`:553-559` |
| offset 非递减、颜色 clamp | `plutovg/source/plutovg-paint.c:413-434` |
| 1024 色表、查表、线性/径向取样 | `plutovg/source/plutovg-blend.c:7`、`:164-235`、`:237-297`、`:1016-1075` |
| source-over 合成 | `plutovg/source/plutovg-blend.c:485-502` |
