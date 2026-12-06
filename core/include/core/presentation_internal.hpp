#pragma once

// 四个模块的构造入口（只在 core/presentation 内部与单测里用；
// 页面走 presentation.hpp 的 createPresentationModule 工厂）。

#include "core/presentation.hpp"

namespace osp::deploy {

// 每个模块的主色与底槽色：同一份 Scene 在不同模块里画出不同像素，
// 这是「真的拆开了」的可验证依据。
struct ModuleColor
{
    COLORREF fill = RGB(58, 150, 240);
    COLORREF track = RGB(52, 62, 78);
};

// 把 Scene 里用户配的颜色叠到模块默认色上：配了就用配的，没配就用模块自己的默认色。
// 为什么放在这里而不是每个模块里各写一遍：四个模块的默认色不同，
// 「哪些值被用户覆盖了」这件事必须只有一处判断，否则同一个配置在四个模块里表现不一致。
ModuleColor resolveColors(const Scene& scene, ModuleColor defaults);
// 强调色（SC 的 Lab_DM1_FontHotColor）：没配就用模块默认的高亮色
COLORREF resolveHotColor(const Scene& scene, COLORREF fallback);

ModuleColor gridColors();
ModuleColor trueTransColors();
ModuleColor colorBarColors();
ModuleColor imageColors();

PresentationModule* createGridModule();
PresentationModule* createTrueTransModule();
PresentationModule* createColorBarModule();
PresentationModule* createImageModule();

} // namespace osp::deploy
