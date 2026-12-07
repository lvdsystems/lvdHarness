// SPDX-License-Identifier: Apache-2.0
#include "app/undo_texts.h"

#include <QCoreApplication>

namespace lvd::app {

namespace {

// Every undo step name used by core, layout, route3d, formboard, label and the app, for lupdate. A name missing here
// is shown in English.
[[maybe_unused]] const char* const kNames[] = {
    QT_TRANSLATE_NOOP("UndoText", "Add branch point"),
    QT_TRANSLATE_NOOP("UndoText", "Add cable"),
    QT_TRANSLATE_NOOP("UndoText", "Add component"),
    QT_TRANSLATE_NOOP("UndoText", "Add connector"),
    QT_TRANSLATE_NOOP("UndoText", "Add covering"),
    QT_TRANSLATE_NOOP("UndoText", "Add identification label"),
    QT_TRANSLATE_NOOP("UndoText", "Add label"),
    QT_TRANSLATE_NOOP("UndoText", "Add peg"),
    QT_TRANSLATE_NOOP("UndoText", "Add routing aid"),
    QT_TRANSLATE_NOOP("UndoText", "Add segment"),
    QT_TRANSLATE_NOOP("UndoText", "Add splice"),
    QT_TRANSLATE_NOOP("UndoText", "Add terminal"),
    QT_TRANSLATE_NOOP("UndoText", "Add tie"),
    QT_TRANSLATE_NOOP("UndoText", "Add wire"),
    QT_TRANSLATE_NOOP("UndoText", "Add wire with splice"),
    QT_TRANSLATE_NOOP("UndoText", "Add wires"),
    QT_TRANSLATE_NOOP("UndoText", "Apply naming rules"),
    QT_TRANSLATE_NOOP("UndoText", "Board settings"),
    QT_TRANSLATE_NOOP("UndoText", "Connect wire"),
    QT_TRANSLATE_NOOP("UndoText", "Create topology nodes"),
    QT_TRANSLATE_NOOP("UndoText", "Delete"),
    QT_TRANSLATE_NOOP("UndoText", "Delete cable"),
    QT_TRANSLATE_NOOP("UndoText", "Delete component"),
    QT_TRANSLATE_NOOP("UndoText", "Delete connector"),
    QT_TRANSLATE_NOOP("UndoText", "Delete splice"),
    QT_TRANSLATE_NOOP("UndoText", "Delete terminal"),
    QT_TRANSLATE_NOOP("UndoText", "Delete topology"),
    QT_TRANSLATE_NOOP("UndoText", "Delete wire"),
    QT_TRANSLATE_NOOP("UndoText", "Edit 3D path"),
    QT_TRANSLATE_NOOP("UndoText", "Edit allowance"),
    QT_TRANSLATE_NOOP("UndoText", "Edit cable"),
    QT_TRANSLATE_NOOP("UndoText", "Edit component"),
    QT_TRANSLATE_NOOP("UndoText", "Edit connector"),
    QT_TRANSLATE_NOOP("UndoText", "Edit covering"),
    QT_TRANSLATE_NOOP("UndoText", "Edit harness properties"),
    QT_TRANSLATE_NOOP("UndoText", "Edit label"),
    QT_TRANSLATE_NOOP("UndoText", "Edit mechanical context"),
    QT_TRANSLATE_NOOP("UndoText", "Edit segment"),
    QT_TRANSLATE_NOOP("UndoText", "Edit splice"),
    QT_TRANSLATE_NOOP("UndoText", "Edit terminal"),
    QT_TRANSLATE_NOOP("UndoText", "Edit tie"),
    QT_TRANSLATE_NOOP("UndoText", "Edit wire"),
    QT_TRANSLATE_NOOP("UndoText", "Fill down"),
    QT_TRANSLATE_NOOP("UndoText", "Fix segment lengths"),
    QT_TRANSLATE_NOOP("UndoText", "Fixed lengths"),
    QT_TRANSLATE_NOOP("UndoText", "Free segment lengths"),
    QT_TRANSLATE_NOOP("UndoText", "Import wire list"),
    QT_TRANSLATE_NOOP("UndoText", "Label rules"),
    QT_TRANSLATE_NOOP("UndoText", "Lengths from 3D"),
    QT_TRANSLATE_NOOP("UndoText", "Lengths from topology"),
    QT_TRANSLATE_NOOP("UndoText", "Make cable"),
    QT_TRANSLATE_NOOP("UndoText", "Merge wires"),
    QT_TRANSLATE_NOOP("UndoText", "Move"),
    QT_TRANSLATE_NOOP("UndoText", "Move in 3D"),
    QT_TRANSLATE_NOOP("UndoText", "Move nodes"),
    QT_TRANSLATE_NOOP("UndoText", "Move peg"),
    QT_TRANSLATE_NOOP("UndoText", "Move view"),
    QT_TRANSLATE_NOOP("UndoText", "Move wire ends"),
    QT_TRANSLATE_NOOP("UndoText", "Orient in 3D"),
    QT_TRANSLATE_NOOP("UndoText", "Paste"),
    QT_TRANSLATE_NOOP("UndoText", "Place in 3D from layout"),
    QT_TRANSLATE_NOOP("UndoText", "Place on the context"),
    QT_TRANSLATE_NOOP("UndoText", "Remove mechanical context"),
    QT_TRANSLATE_NOOP("UndoText", "Remove peg"),
    QT_TRANSLATE_NOOP("UndoText", "Remove waiver"),
    QT_TRANSLATE_NOOP("UndoText", "Remove waivers"),
    QT_TRANSLATE_NOOP("UndoText", "Reset pegs"),
    QT_TRANSLATE_NOOP("UndoText", "Reset sheet layout"),
    QT_TRANSLATE_NOOP("UndoText", "Set wire part"),
    QT_TRANSLATE_NOOP("UndoText", "Splice wire"),
    QT_TRANSLATE_NOOP("UndoText", "Tidy wires"),
    QT_TRANSLATE_NOOP("UndoText", "Turn connector"),
    QT_TRANSLATE_NOOP("UndoText", "Update lengths"),
    QT_TRANSLATE_NOOP("UndoText", "Waive"),
};

}  // namespace

QString undoText(const std::string& text) {
    const QString s = QString::fromStdString(text);
    static const QString kSpliceInto = QStringLiteral("Splice into ");
    if (s.startsWith(kSpliceInto))  // "Splice into W3"
        return QCoreApplication::translate("UndoText", "Splice into %1").arg(s.mid(kSpliceInto.size()));
    return QCoreApplication::translate("UndoText", text.c_str());
}

}  // namespace lvd::app
