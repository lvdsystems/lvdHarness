// SPDX-License-Identifier: Apache-2.0
#pragma once
// Formboard stage (SPEC FRM-01..07): the needle bed at 1:1, with exports to tiled or single-sheet PDF, DXF and the
// peg drilling list. Branches are rotated by dragging their nodes; segment lengths stay locked.

#include <QGraphicsScene>
#include <QHash>
#include <QPageSize>
#include <QWidget>

#include <optional>

#include "core/error.h"
#include "formboard/formboard.h"

class QDoubleSpinBox;
class QComboBox;
class QLabel;
class QPainter;

namespace lvd::app {

class Session;
class Selection;

// Paints the board in board millimetres (the painter is set up so that 1 unit = 1 mm).
void paintBoard(QPainter& p, const formboard::Board& b, const QString& title);

// 1:1 PDF: tiled on `tile` pages (landscape) with overlap and alignment marks, or on one sheet of the board size
// when `tile` is invalid. Returns the number of pages.
core::Result<int> exportBoardPdf(const formboard::Board& b, const QString& title, const QString& file, std::optional<QPageSize> tile);

class FormboardScene final : public QGraphicsScene {
    Q_OBJECT

public:
    FormboardScene(Session& session, QObject* parent = nullptr);
    ~FormboardScene() override;
    void rebuild();
    void scheduleRebuild();
    const formboard::Board& board() const { return m_board; }
    // FRM-04, at a board position (mm): one undo step each; false with a message when refused.
    bool addPegAt(QPointF at);
    bool removePegAt(QPointF at);

signals:
    void message(const QString& text);

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

private:
    Session& m_session;
    formboard::Board m_board;
    QString m_title;
    bool m_pending = false;
    QHash<QString, QPointF> m_press;
    std::optional<QPointF> m_pegPress;  // a peg grip pressed, its position then
};

class FormboardPage final : public QWidget {
    Q_OBJECT

public:
    FormboardPage(Session& session, QWidget* parent = nullptr);
    void refresh();
    void zoomToFit();
    FormboardScene* scene() { return m_scene; }
    // FRM-03: turns/folds the harness so that it fits the board (one undo step); false when nothing fits.
    bool fitToBoard();

signals:
    void message(const QString& text);

private:
    void exportPdf(bool tiled);
    void exportText(bool dxf);
    void applySettings();

    Session& m_session;
    FormboardScene* m_scene = nullptr;
    class NetlistView* m_view = nullptr;
    QDoubleSpinBox* m_width = nullptr;
    QDoubleSpinBox* m_height = nullptr;
    QDoubleSpinBox* m_spacing = nullptr;
    QComboBox* m_tile = nullptr;
    QLabel* m_status = nullptr;
    bool m_filling = false;
};

}  // namespace lvd::app
