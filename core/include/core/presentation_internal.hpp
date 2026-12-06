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

ModuleColor gridColors();
ModuleColor trueTransColors();
ModuleColor colorBarColors();
ModuleColor imageColors();

PresentationModule* createGridModule();
PresentationModule* createTrueTransModule();
PresentationModule* createColorBarModule();
PresentationModule* createImageModule();

} // namespace osp::deploy
