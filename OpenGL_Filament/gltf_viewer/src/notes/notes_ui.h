#pragma once

#include "notes_app.h"

namespace notes {

// 暗色主题
void uiApplyStyle();

// 整页界面：顶部工具栏 + 可滚动的纸（标题 / 内嵌 3D / 正文 / 手写区）
void uiDraw(App& a);

}  // namespace notes
