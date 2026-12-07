// SPDX-License-Identifier: Apache-2.0
#pragma once
// UI-04: the names of the undo steps come from the Qt-free core in English; the menus show them translated.

#include <QString>

#include <string>

namespace lvd::app {

// The undo step name `text` in the language of the user interface (as is when there is no translation).
QString undoText(const std::string& text);

}  // namespace lvd::app
