// SPDX-License-Identifier: Apache-2.0
#pragma once
// Drawing sheet set of a harness (SPEC DRW-01..03, DRW-05, DRW-06, DRW-08, DRW-09). In order:
//   wiring diagram (the netlist scaled into the frame), wire list sheets, assembly drawing (flattened harness with
//   segment lengths, balloons, connector face views, coverings, BOM and notes), cut list sheets, pin-out sheets.
// Every sheet has the frame and the title block filled from the harness properties. One painting code drives the
// preview, the vector PDF and the DXF (through DxfPaintDevice). Sheets are regenerated from the design on every
// change (DRW-07; manual placement of views is not kept yet).

#include <QDialog>
#include <QImage>
#include <QPageSize>
#include <QRectF>
#include <QWidget>

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "bom/bom.h"
#include "core/error.h"
#include "draw/dxf_reader.h"
#include "lib/part.h"
#include "table/table.h"

class QPainter;
class QPrinter;
class QComboBox;
class QLabel;
class QGraphicsScene;
class QGraphicsView;
class QScrollArea;
class QVBoxLayout;

namespace lvd::app {

class Session;
class NetlistScene;

enum class SheetKind { Diagram, WireList, Assembly, CutList, Pinout };

class DrawingSet {
public:
    DrawingSet(Session& session, NetlistScene& scene) : m_session(session), m_scene(scene) {}

    // A table, or the part of one, placed on a sheet (mm from the top-left corner of the sheet).
    struct TableBlock {
        int table = 0;  // pin-out: connector index; other kinds: 0
        int first = 0;
        int count = 0;
        double x = 0.0, y = 0.0, width = 0.0;
    };
    struct Page {
        SheetKind kind = SheetKind::Diagram;
        std::vector<TableBlock> blocks;
    };
    // Everything derived from the design for one set of sheets, computed once per export or preview.
    struct Plan {
        table::Sheet wires, cuts;
        std::vector<table::Sheet> pinouts;
        bom::Bom bom;
        std::vector<Page> pages;
    };

    // A movable view of the assembly sheet (DRW-07): its name in the sheet layout ("harness", "bom", "notes",
    // "face:<connector id>"), its box in sheet mm and a title for the editor.
    struct ViewBox {
        std::string view;
        QRectF rect;
        QString title;
        bool resizable = false;
    };
    std::vector<ViewBox> assemblyViews(const Plan& plan, const QPageSize& size) const;

    Plan plan(const QPageSize& size) const;
    int pageCount(const QPageSize& size) const { return static_cast<int>(plan(size).pages.size()); }
    // Paints one sheet with `pxPerMm` device pixels per millimetre (no world transform needed).
    void paintPage(QPainter& p, double pxPerMm, const Plan& plan, int page, const QPageSize& size);
    void paintPage(QPainter& p, double pxPerMm, int page, const QPageSize& size) { paintPage(p, pxPerMm, plan(size), page, size); }
    // `sheets`: the sheets to write, numbered from 1 (DRW-11); empty for all. A number outside the set fails.
    core::Result<int> exportPdf(const QString& file, const QPageSize& size, const std::vector<int>& sheets = {});
    // DRW-08: every sheet on `printer` (set up by the system print dialog), scaled into its printable area.
    core::Result<int> print(QPrinter& printer, const QPageSize& size);
    // One DXF file per sheet: "<base>-1.dxf", "<base>-2.dxf"... numbered by sheet (DRW-08). Returns the files written.
    core::Result<QStringList> exportDxf(const QString& baseFile, const QPageSize& size, const std::vector<int>& sheets = {});
    // DRW-11: one SVG or PNG file per sheet, named as the DXF files; PNG at `dpi` on a white background.
    core::Result<QStringList> exportSvg(const QString& baseFile, const QPageSize& size, const std::vector<int>& sheets = {});
    core::Result<QStringList> exportPng(const QString& baseFile, const QPageSize& size, int dpi, const std::vector<int>& sheets = {});
    // One sheet (from 1) as an image at `dpi`, white background (AI-07 preview).
    core::Result<QImage> renderSheet(int sheet, const QPageSize& size, int dpi);

    // DRW-01: the title block. An imported DXF, "sheet_templates/title_block.dxf" in the project's library folder,
    // else in the company library; else the built-in one (nullptr). Read again when the file changes; a file that
    // cannot be read gives the built-in one and its reason in titleBlockProblem(). Its texts may hold the fields
    // {title} {pn} {rev} {sheet} {sheets} {project} {status} {size} {author} {date} {tool}.
    const draw::DxfDrawing* titleBlock() const;
    std::filesystem::path titleBlockFile() const;  // the file in use; empty for the built-in one
    QString titleBlockProblem() const { return m_titleProblem; }
    static std::filesystem::path titleBlockPath(const std::filesystem::path& libraryDir);
    // The places a title block is looked for, in order: the project library, the company library (empty if none).
    std::vector<std::filesystem::path> titleBlockDirs() const;
    // Size of the title block in use (mm).
    double titleWidth() const;
    double titleHeight() const;

private:
    static core::Result<std::vector<int>> sheetIndexes(const Plan& plan, const std::vector<int>& sheets);
    mutable std::optional<draw::DxfDrawing> m_title;
    mutable std::filesystem::path m_titleFile;
    mutable std::filesystem::file_time_type m_titleTime{};
    mutable QString m_titleProblem;
    void paintTitleBlock(QPainter& p, double k, const draw::DxfDrawing& t, double right, double bottom, const std::map<QString, QString>& fields);
    void paintBuiltInTitle(QPainter& p, double k, double tx, double ty, int page, const Plan& plan, const QPageSize& size,
                           const QString& date, const QString& status);
    void paintRevisions(QPainter& p, double k, double tx, double bottom);
    // Boxes of the assembly sheet views: automatic positions, replaced by the harness' sheet layout where placed.
    struct AssemblyLayout {
        QRectF harness, bom, notes;  // sheet mm
        int bomRows = 0;
        double scale = 1.0;          // flattened harness mm -> sheet mm
        QPointF origin;
        struct Face {
            core::Id connector;
            std::string view;
            QRectF box;      // face square plus the caption below it
            QPointF anchor;  // back of the connector body, for the leader of a moved face view
            lib::ConnectorDef def;
            std::string refdes;
        };
        std::vector<Face> faces;
        std::set<std::string> moved;  // views with a manual placement
    };
    AssemblyLayout assemblyLayout(const Plan& plan, const QPageSize& size) const;
    void paintFrame(QPainter& p, double k, const Plan& plan, int page, const QPageSize& size);
    void paintAssembly(QPainter& p, double k, const Plan& plan, const QPageSize& size);
    Session& m_session;
    NetlistScene& m_scene;
};

// Arranging the assembly sheet (DRW-07): the sheet as rendered, with a frame on each movable view. Dropping a frame
// stores its placement in the harness (one undo step) and renders the sheet again.
class ArrangeSheetDialog final : public QDialog {
    Q_OBJECT

public:
    ArrangeSheetDialog(Session& session, DrawingSet& drawing, const QPageSize& size, QWidget* parent = nullptr);
    // What a drag does: places `view` with its top-left corner at `topLeft` (sheet mm), and its size when given.
    bool moveView(const std::string& view, QPointF topLeft, QSizeF size = {});
    int frameCount() const;
    void rebuild();

private:
    Session& m_session;
    DrawingSet& m_drawing;
    QPageSize m_size;
    QGraphicsScene* m_scene = nullptr;
    QGraphicsView* m_view = nullptr;
};

// Drawings stage: sheet size, preview of every sheet, PDF and DXF export.
class DrawingsPage final : public QWidget {
    Q_OBJECT

public:
    DrawingsPage(Session& session, NetlistScene& scene, QWidget* parent = nullptr);
    void refresh();
    int pageCount() const { return m_pages; }
    DrawingSet& drawing() { return m_drawing; }
    // DRW-01: copies a DXF title block into the project library (or the company library) after reading it; false
    // with a message when it cannot be read or written. removeProjectTitleBlock() goes back to the company or
    // built-in one.
    bool importTitleBlock(const QString& dxfFile, bool company);
    bool removeProjectTitleBlock();

signals:
    void message(const QString& text);
    void pagesChanged(int pages);

private:
    QPageSize pageSize() const;
    void exportPdf();
    void exportDxf();
    void importTitleBlockDialog(bool company);

    Session& m_session;
    DrawingSet m_drawing;
    QComboBox* m_size = nullptr;
    QLabel* m_titleInfo = nullptr;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_sheets = nullptr;
    QVBoxLayout* m_sheetLayout = nullptr;
    int m_pages = 0;
};

}  // namespace lvd::app
