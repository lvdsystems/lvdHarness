// SPDX-License-Identifier: Apache-2.0
#pragma once
// Library browser (LIB-07) with part-number configurator (LIB-04) and a 2D face view of connectors.

#include <QDialog>
#include <QMap>
#include <QWidget>

#include <functional>
#include <optional>

#include "lib/library.h"

class QComboBox;
class QPainter;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace lvd::app {

class Session;

// Drag and drop of a part from the library panel (UI-05): the data is the part number in UTF-8.
inline constexpr const char* kPartMimeType = "application/x-lvdharness-part";

// Paints the mating face (outline and cavities, y up) fitted into `area`. Cavity names are written when a cavity
// is larger than `minLabelPx` device pixels. Used by FaceView and the assembly drawing.
void paintFace(QPainter& p, const QRectF& area, const lib::ConnectorDef& def, const QMap<QString, QColor>& colors, QColor ink,
               QColor base, double minLabelPx = 7.0);

// Mating-face view of a connector: outline and cavities, optionally coloured per cavity.
class FaceView final : public QWidget {
    Q_OBJECT

public:
    explicit FaceView(QWidget* parent = nullptr);
    void setConnector(std::optional<lib::ConnectorDef> def, QMap<QString, QColor> cavityColors = {});
    QSize sizeHint() const override { return {220, 160}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::optional<lib::ConnectorDef> m_def;
    QMap<QString, QColor> m_colors;
};

// One combo box per generator option; shows the resulting part number and description.
class ConfiguratorDialog final : public QDialog {
    Q_OBJECT

public:
    ConfiguratorDialog(const lib::Library& library, const lib::GeneratorInfo& generator, QWidget* parent = nullptr);
    QString partNumber() const { return m_partNumber; }

private:
    void update();

    const lib::Library& m_library;
    const lib::GeneratorInfo& m_generator;
    std::vector<QComboBox*> m_combos;
    QLabel* m_pn = nullptr;
    QLabel* m_description = nullptr;
    FaceView* m_face = nullptr;
    QPushButton* m_ok = nullptr;
    QString m_partNumber;
};

class LibraryPanel final : public QWidget {
    Q_OBJECT

public:
    explicit LibraryPanel(Session& session, QWidget* parent = nullptr);

    // The part number currently chosen (selected record, exact search match, or last configured), if any.
    QString chosenPartNumber() const { return m_chosen; }

signals:
    // The user wants to use `partNumber` (double-click or the Use button): place a connector, or assign the
    // wire part to the selected wires, depending on its kind.
    void partActivated(const QString& partNumber);
    void message(const QString& text);

public:
    // LIB-12: opens the part editor for a new part (blank connector, or a copy of the chosen part) or for the chosen
    // company/project record; the saved part becomes the chosen one.
    void newPart(bool fromChosen);
    void editChosen();
    // LIB-12: deletes the chosen company/project record from its file after a confirmation that says where the open
    // project uses it. Returns true when deleted.
    bool deleteChosen();
    // Replaces the confirmation question (tests); returns true to go on.
    void setConfirmer(std::function<bool(const QString& text)> confirm) { m_confirm = std::move(confirm); }
    // Search text (tests).
    void setSearchText(const QString& text);

protected:
    // A drag from a part record carries its part number to the netlist canvas (kPartMimeType).
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void repopulate();
    void showPreview(const QString& partNumber);
    void onCurrentItemChanged(QTreeWidgetItem* item);
    void activate(QTreeWidgetItem* item);
    void openEditor(lib::Part start, bool editing);

    Session& m_session;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_info = nullptr;
    FaceView* m_face = nullptr;
    QPushButton* m_use = nullptr;
    QPushButton* m_configure = nullptr;
    QPushButton* m_new = nullptr;
    QPushButton* m_edit = nullptr;
    QPushButton* m_delete = nullptr;
    std::function<bool(const QString&)> m_confirm;
    QPoint m_dragStart;
    QTimer* m_searchTimer = nullptr;
    QString m_chosen;
};

}  // namespace lvd::app
