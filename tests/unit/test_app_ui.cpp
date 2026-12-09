// SPDX-License-Identifier: Apache-2.0
// Main window, offscreen (UI-01, NET-01..04, NET-21, CHK-01). Runs with QT_QPA_PLATFORM=offscreen.
#include <gtest/gtest.h>

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>

#include <filesystem>

#ifdef _WIN32
#include <crtdbg.h>
#include <cstdlib>
#endif

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QLineEdit>
#include <QMenuBar>
#include <QPainter>
#include <QTableWidget>
#include <QTranslator>

#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QListWidget>

#include <QProcess>

#include "app/assistant.h"
#include "app/color_picker.h"
#include "app/drawing.h"
#include "app/drawing_export.h"
#include "mcp/agent_session.h"
#include "mcp/server.h"
#include "app/main_window.h"
#include "app/wire_colors.h"
#include "app/output_pages.h"
#include "app/pin_dialog.h"
#include "app/formboard_page.h"
#include "app/layout_page.h"
#include "app/route3d_page.h"
#include "app/viewport3d.h"
#include "geom/kernel.h"
#include "io/step/step_export.h"
#include "route3d/context.h"

#include <QDoubleSpinBox>
#include <QDate>
#include <QElapsedTimer>
#include <QGroupBox>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QThread>
#include <QTreeWidget>
#include "app/label_page.h"
#include "app/command_palette.h"
#include "app/harness_dialog.h"
#include "app/help.h"
#include "app/table_view.h"
#include "app/undo_texts.h"
#include <QFileInfo>
#include <QMenu>
#include <QTextBrowser>
#include "app/units.h"
#include "draw/dxf_writer.h"
#include <QDir>
#include <QDockWidget>
#include <QGraphicsItem>
#include <QPrinter>
#include <QSettings>
#include <QUuid>
#include <QTemporaryDir>
#include <fstream>
#include "app/library_dock.h"
#include "app/part_editor.h"
#include "app/system_view.h"
#include "bom/bom.h"
#include "label/label.h"
#include "table/table.h"
#include "formboard/formboard.h"
#include "app/panels.h"
#include "layout/layout.h"
#include "app/selection.h"
#include "app/netlist_scene.h"
#include "app/selection.h"
#include "app/session.h"
#include "app/table_models.h"
#include "core/harness_io.h"
#include "core/naming.h"
#include "core/ops.h"
#include "core/uuid.h"

namespace fs = std::filesystem;
using namespace lvd;
using app::MainWindow;

namespace {

void settle() {
    for (int i = 0; i < 5; ++i) QCoreApplication::processEvents();
}

// A private copy of the demo project, removed afterwards.
class DemoCopy {
public:
    DemoCopy() : m_dir(fs::temp_directory_path() / ("lvdh_ui_" + core::newUuid())) {
        fs::copy(fs::path(LVD_TEST_DATA_DIR) / "demo", m_dir, fs::copy_options::recursive);
    }
    ~DemoCopy() {
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    QString project() const { return QString::fromStdWString((m_dir / "demo.lvdhp").wstring()); }
    fs::path harnessFile() const { return m_dir / "harnesses" / "W1.lvdhw"; }
    const fs::path& dir() const { return m_dir; }

private:
    fs::path m_dir;
};

const core::Wire* wireNamed(const core::Harness& h, const std::string& name) {
    for (const core::Wire& w : h.wires)
        if (w.name == name) return &w;
    return nullptr;
}

}  // namespace

TEST(UI_01, OpensTheDemoProject) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    EXPECT_EQ(w.wireModel()->rowCount(), 5);
    EXPECT_EQ(w.connectorModel()->rowCount(), 2);
    EXPECT_EQ(w.netlistScene()->blockCount(), 3);  // P1, P2, SP1
    EXPECT_EQ(w.netlistScene()->wireCount(), 5);
    EXPECT_EQ(w.wireModel()->data(w.wireModel()->index(0, app::WireTableModel::From), Qt::DisplayRole).toString(), "P1.1");
    EXPECT_EQ(w.wireModel()->data(w.wireModel()->index(0, app::WireTableModel::Awg), Qt::DisplayRole).toString(), "22");
    EXPECT_EQ(w.connectorModel()->data(w.connectorModel()->index(0, app::ConnectorTableModel::Wired), Qt::DisplayRole).toString(),
              "4 / 9");  // cavities 1, 2, 3, 6 (the shield drain on 5 is not a wire)
    w.problemsModel()->recheckNow();
    EXPECT_EQ(w.problemsModel()->errors(), 0);
    EXPECT_GT(w.problemsModel()->warnings(), 0);  // unused cavities without treatment
}

TEST(NET_03, TableEditUpdatesCanvasAndUndo) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* m = w.wireModel();
    ASSERT_TRUE(m->setData(m->index(0, app::WireTableModel::To), "P2.4", Qt::EditRole));
    ASSERT_TRUE(m->setData(m->index(0, app::WireTableModel::Length), "512.5", Qt::EditRole));
    EXPECT_FALSE(m->setData(m->index(0, app::WireTableModel::To), "P9.1", Qt::EditRole));  // no such connector
    const core::Harness& h = w.session().current()->harness();
    EXPECT_EQ(h.wires[0].to.cavity, "4");
    EXPECT_DOUBLE_EQ(h.wires[0].length, 512.5);
    settle();
    EXPECT_EQ(w.netlistScene()->wireCount(), 5);
    w.session().current()->undo();
    w.session().current()->undo();
    EXPECT_EQ(w.session().current()->harness().wires[0].to.cavity, "1");
    EXPECT_FALSE(w.session().modified());
}

TEST(NET_21, SelectionIsShared) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    const core::Id wid = w.session().current()->harness().wires[2].id;
    w.selection().set({wid}, nullptr);
    settle();
    int selectedWires = 0;
    for (QGraphicsItem* it : w.netlistScene()->selectedItems()) (void)it, ++selectedWires;
    EXPECT_EQ(selectedWires, 1);
    w.deleteSelection();
    EXPECT_EQ(w.session().current()->harness().wires.size(), 4u);
    settle();
    EXPECT_EQ(w.netlistScene()->wireCount(), 4);
}

TEST(NET_02, PlaceConnectorAndConnectByEndpoint) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    w.placePart("DB-25P");
    settle();
    const core::Harness& h = w.session().current()->harness();
    ASSERT_EQ(h.connectors.size(), 3u);
    const core::Connector& p3 = h.connectors.back();
    EXPECT_EQ(p3.refdes, "P3");
    EXPECT_EQ(p3.part.library, "dsub");
    ASSERT_TRUE(p3.diagram.has_value());
    const auto pos = w.netlistScene()->blockPosition(p3.id);
    ASSERT_TRUE(pos.has_value());

    // The endpoint under cavity row 1 of the new block is P3.1.
    const QPointF row1 = *pos + QPointF(100, 22 + 9);
    auto e = w.netlistScene()->endpointAt(row1);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->cavity, "1");

    // Assign a wire part to the selected wire from the library.
    w.selection().set({h.wires[0].id}, nullptr);
    w.placePart("M22759/32-20-6");
    EXPECT_EQ(w.session().current()->harness().wires[0].part.mpn, "M22759/32-20-6");
    EXPECT_EQ(w.session().current()->harness().wires[0].color, "BU");
    w.problemsModel()->recheckNow();
    EXPECT_EQ(w.problemsModel()->errors(), 0);  // 20 AWG fits a size-20 D-Sub contact
    w.selection().set({w.session().current()->harness().wires[0].id}, nullptr);
    w.placePart("M22759/32-16-6");
    w.problemsModel()->recheckNow();
    EXPECT_EQ(w.problemsModel()->errors(), 2);  // 16 AWG fits neither end (CHK-02)
}

TEST(NET_04, PasteAddsRowsAsOneUndoStep) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    w.addWire();  // W4, current cell = From
    auto* doc = w.session().current();
    const std::size_t before = doc->undoCount();
    // Simulate the view's paste through the public API of the model, as HarnessTableView does.
    doc->beginGroup("Paste");
    const int row = w.wireModel()->rowCount() - 1;
    ASSERT_TRUE(w.wireModel()->setData(w.wireModel()->index(row, app::WireTableModel::From), "P1.4", Qt::EditRole));
    ASSERT_TRUE(w.wireModel()->setData(w.wireModel()->index(row, app::WireTableModel::To), "P2.5", Qt::EditRole));
    ASSERT_TRUE(w.wireModel()->setData(w.wireModel()->index(row, app::WireTableModel::Signal), "SPARE", Qt::EditRole));
    doc->endGroup();
    EXPECT_EQ(doc->undoCount(), before + 1);
    const core::Wire* w4 = wireNamed(doc->harness(), "W4");
    ASSERT_NE(w4, nullptr);
    EXPECT_EQ(w4->signal, "SPARE");
    doc->undo();
    EXPECT_TRUE(wireNamed(doc->harness(), "W4")->from.isOpen());
}

TEST(PRJ_09, SaveWritesTheHarnessFile) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* m = w.wireModel();
    ASSERT_TRUE(m->setData(m->index(1, app::WireTableModel::Signal), "GND", Qt::EditRole));
    EXPECT_TRUE(w.session().modified());
    ASSERT_TRUE(w.save());
    EXPECT_FALSE(w.session().modified());
    auto h = core::loadHarnessFile(demo.harnessFile());
    ASSERT_TRUE(h);
    EXPECT_EQ(h->wires[1].signal, "GND");
}

TEST(NET_14, CavityContactsAndTreatment) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto& doc = *w.session().current();
    const core::Id p1 = doc.harness().connectors[0].id;  // DE-9S
    w.selection().set({p1}, nullptr);
    settle();
    auto* props = w.findChild<app::PropertiesPanel*>();
    ASSERT_NE(props, nullptr);
    ASSERT_EQ(props->cavityTable()->rowCount(), 9);
    const std::size_t before = doc.undoCount();
    props->setContactForRows({0, 1, 2}, "M39029/63-368");  // cavities 1..3
    settle();
    EXPECT_EQ(doc.undoCount(), before + 1);
    const core::Connector& c = doc.harness().connectors[0];
    int withContact = 0;
    for (const core::CavityUse& u : c.cavities)
        if (u.contact.mpn == "M39029/63-368") ++withContact;
    EXPECT_EQ(withContact, 3);
    EXPECT_EQ(props->cavityTable()->item(1, 3)->text(), "M39029/63-368");
    props->setContactForRows({3}, "DE-9S");  // not a contact: refused
    EXPECT_EQ(doc.undoCount(), before + 1);
    doc.undo();
    EXPECT_EQ(doc.harness().connectors[0].cavities.size(), 1u);  // only the original "9 empty"
}

TEST(NET_06, CableFromLibraryPart) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto& doc = *w.session().current();
    // Group W2 and W3 into a shielded pair.
    w.selection().set({doc.harness().wires[1].id, doc.harness().wires[2].id}, nullptr);
    w.placePart("M27500-22SB2T23");
    ASSERT_EQ(doc.harness().cables.size(), 2u);
    const core::Cable& c2 = doc.harness().cables.back();
    EXPECT_EQ(c2.name, "C2");
    EXPECT_EQ(c2.kind, core::CableKind::TwistedPair);
    EXPECT_TRUE(c2.shield.present);
    EXPECT_EQ(doc.harness().wires[1].cable, c2.id);
    EXPECT_EQ(doc.harness().wires[1].color, "WH");  // Table III A
    EXPECT_EQ(doc.harness().wires[2].color, "BU");
    EXPECT_TRUE(doc.harness().wires[1].part.empty());
    w.problemsModel()->recheckNow();
    EXPECT_EQ(w.problemsModel()->errors(), 0);
    // Nothing selected: a new cable with open cores.
    w.selection().clear(nullptr);
    w.placePart("M27500-24SB3T23");
    ASSERT_EQ(doc.harness().cables.size(), 3u);
    EXPECT_EQ(doc.harness().cables.back().cores.size(), 3u);
    EXPECT_EQ(doc.harness().cables.back().kind, core::CableKind::TwistedTriple);
    EXPECT_EQ(doc.harness().wires.back().color, "OG");
}

TEST(DRW_02, WiringDiagramPdfAndBomPage) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    w.bomPage()->refresh();
    EXPECT_EQ(w.bomPage()->lineCount(), 5);
    app::DrawingSet drawing(w.session(), *w.netlistScene());
    const QPageSize a3(QPageSize::A3);
    // Diagram, wire list, assembly (the demo has a topology), cut list, pin-outs (P1 and P2 on one A3 sheet).
    const app::DrawingSet::Plan plan = drawing.plan(a3);
    std::vector<app::SheetKind> kinds;
    for (const auto& pg : plan.pages) kinds.push_back(pg.kind);
    EXPECT_EQ(kinds, (std::vector<app::SheetKind>{app::SheetKind::Diagram, app::SheetKind::WireList, app::SheetKind::Assembly,
                                                  app::SheetKind::CutList, app::SheetKind::Pinout}));
    ASSERT_EQ(plan.pages.back().blocks.size(), 2u);
    EXPECT_EQ(plan.pages.back().blocks[1].count, 15);
    // On A4 the pin-out tables still fit; every block stays above the title block.
    for (const auto& pg : drawing.plan(QPageSize(QPageSize::A4)).pages)
        for (const auto& b : pg.blocks) EXPECT_LE(b.y + 13 + 6.0 * b.count, 210 - 10 - 32 + 0.01);
    const QString pdf = QString::fromStdWString((fs::temp_directory_path() / ("lvdh_" + core::newUuid() + ".pdf")).wstring());
    auto r = drawing.exportPdf(pdf, a3);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(*r, 5);
    const auto size = fs::file_size(pdf.toStdWString());
    EXPECT_GT(size, 2000u);
    fs::remove(pdf.toStdWString());
    // A preview page renders without a document change.
    QImage img(420 * 2, 297 * 2, QImage::Format_RGB32);
    QPainter p(&img);
    drawing.paintPage(p, 2.0, 0, a3);
    p.end();
    EXPECT_FALSE(w.session().modified());
    // DXF (DRW-08): one file per sheet, text and outlines from the same painting code.
    const fs::path dxfDir = fs::temp_directory_path() / ("lvdh_dxf_" + core::newUuid());
    fs::create_directories(dxfDir);
    auto files = drawing.exportDxf(QString::fromStdWString((dxfDir / "W1.dxf").wstring()), a3);
    ASSERT_TRUE(files) << files.error().message;
    ASSERT_EQ(files->size(), 5);
    auto readAll = [](const QString& f) {
        QFile in(f);
        if (!in.open(QIODevice::ReadOnly)) return QString();
        return QString::fromLatin1(in.readAll());
    };
    const QString wireList = readAll(files->at(1)), cut = readAll(files->at(3)), diagram = readAll(files->at(0));
    EXPECT_TRUE(wireList.startsWith("0\r\nSECTION"));
    EXPECT_TRUE(wireList.contains("AC1009"));
    EXPECT_TRUE(wireList.contains("\r\nTEXT\r\n"));
    EXPECT_TRUE(wireList.contains("WIRE LIST"));
    EXPECT_TRUE(wireList.contains("RS422_TX+"));
    EXPECT_TRUE(cut.contains("Cut length (mm)"));
    EXPECT_TRUE(diagram.contains("POLYLINE"));
    EXPECT_TRUE(diagram.contains("\r\nP1  DE-9S\r\n"));  // the netlist scene goes through the DXF device too
    EXPECT_TRUE(wireList.trimmed().endsWith("EOF"));
    fs::remove_all(dxfDir);
    if (const QString out = qEnvironmentVariable("LVDH_SHEET"); !out.isEmpty()) {
        QImage sheet(420 * 4, 297 * 4, QImage::Format_RGB32);
        for (int i = 0; i < 5; ++i) {
            QPainter q(&sheet);
            drawing.paintPage(q, 4.0, i, a3);
            q.end();
            sheet.save(QString(out).replace(".png", QString("_%1.png").arg(i + 1)));
        }
    }
}

TEST(NET_17, LayoutStage) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    w.selectStage(app::Stage::Layout);
    settle();
    auto* scene = w.layoutPage()->scene();
    auto& doc = *w.session().current();
    // SP1 has no node in the sample: opening the stage gives it one, right of the layout, as one undo step.
    EXPECT_EQ(scene->nodeCount(), 4);
    EXPECT_EQ(scene->segmentCount(), 2);
    EXPECT_EQ(doc.harness().nodes.back().ref, doc.harness().splices[0].id);
    double right = -1e9;
    for (std::size_t i = 0; i + 1 < doc.harness().nodes.size(); ++i)
        if (doc.harness().nodes[i].position) right = std::max(right, doc.harness().nodes[i].position->x);
    EXPECT_GT(doc.harness().nodes.back().position->x, right);
    EXPECT_EQ(doc.undoText(), "Create topology nodes");
    EXPECT_EQ(layout::ensureTerminationNodes(doc), 0u);
    // A connector added in the netlist gets its node the next time a topology stage opens.
    w.selectStage(app::Stage::Netlist);
    core::Connector extra;
    extra.refdes = "P9";
    const core::Id p9 = core::ops::addConnector(doc, extra);
    w.selectStage(app::Stage::Route3d);
    settle();
    EXPECT_TRUE(std::any_of(doc.harness().nodes.begin(), doc.harness().nodes.end(), [&](const core::Node& n) { return n.ref == p9; }));
    doc.undo();  // the node, then the connector
    doc.undo();
    w.selectStage(app::Stage::Layout);
    settle();
    EXPECT_EQ(scene->nodeCount(), 4);
    // Join SP1 to the branch point and take the lengths from the topology.
    ASSERT_TRUE(layout::addSegment(doc, doc.harness().nodes[2].id, doc.harness().nodes.back().id, 80));
    layout::setAllWireLengthMode(doc, core::LengthMode::Auto);
    settle();
    EXPECT_EQ(scene->nodeCount(), 4);
    EXPECT_EQ(scene->segmentCount(), 3);
    EXPECT_EQ(w.wireModel()->data(w.wireModel()->index(1, app::WireTableModel::Length), Qt::DisplayRole).toString(),
              QLocale().toString(380.0, 'g', 12));
    // Delete on the Layout stage removes topology, not netlist objects.
    w.selection().set({doc.harness().segments.back().id}, nullptr);
    w.deleteSelection();
    EXPECT_EQ(doc.harness().segments.size(), 2u);
    EXPECT_EQ(doc.harness().splices.size(), 1u);
    // Coverings (NET-19): add on the selected segment, edit the end in the table, delete by selection.
    const std::size_t covers = doc.harness().coverings.size();
    const core::Id b2 = doc.harness().segments[1].id;
    w.selection().set({b2}, nullptr);
    w.layoutPage()->addCoveringToSelection();
    settle();
    ASSERT_EQ(doc.harness().coverings.size(), covers + 1);
    QTableWidget* ct = w.layoutPage()->coveringTable();
    ASSERT_EQ(ct->rowCount(), static_cast<int>(covers + 1));
    const int row = ct->rowCount() - 1;
    ct->item(row, 3)->setText(QLocale().toString(100.0));
    settle();
    EXPECT_EQ(doc.harness().coverings.back().end, 100.0);
    ct->item(row, 3)->setText(QLocale().toString(999.0));  // beyond the segment: refused
    settle();
    EXPECT_EQ(doc.harness().coverings.back().end, 100.0);
    w.selection().set({doc.harness().coverings.back().id}, nullptr);
    w.deleteSelection();
    EXPECT_EQ(doc.harness().coverings.size(), covers);
    EXPECT_EQ(doc.harness().segments.size(), 2u);
    if (const QString out = qEnvironmentVariable("LVDH_LAYOUT_SHOT"); !out.isEmpty()) {
        doc.undo();
        w.show();
        settle();
        w.layoutPage()->zoomToFit();
        settle();
        w.grab().save(out);
    }
}

TEST(NET_17, DraggingAnEndConnectorMovesItAloneAndStretchesAFreeSegment) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    w.selectStage(app::Stage::Layout);
    settle();
    auto* scene = w.layoutPage()->scene();
    auto& doc = *w.session().current();
    const core::Id p1 = doc.harness().nodes[0].id, p2 = doc.harness().nodes[1].id, branch = doc.harness().nodes[2].id;
    auto drag = [&](QPointF from, QPointF to) {
        auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons) {
            QGraphicsSceneMouseEvent ev(type);
            ev.setScenePos(at);
            ev.setScreenPos(at.toPoint());
            ev.setLastScenePos(from);
            ev.setButtonDownScenePos(Qt::LeftButton, from);
            ev.setButtonDownScreenPos(Qt::LeftButton, from.toPoint());
            ev.setButton(type == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : Qt::LeftButton);
            ev.setButtons(buttons);
            ev.setAccepted(false);
            QApplication::sendEvent(scene, &ev);
        };
        send(QEvent::GraphicsSceneMousePress, from, Qt::LeftButton);
        send(QEvent::GraphicsSceneMouseMove, (from + to) / 2, Qt::LeftButton);
        send(QEvent::GraphicsSceneMouseMove, to, Qt::LeftButton);
        send(QEvent::GraphicsSceneMouseRelease, to, Qt::NoButton);
        settle();
    };
    auto at = [&](const core::Id& id) {
        const core::Point2 p = layout::flatten(doc.harness()).pos.at(id);
        return QPointF(p.x, p.y);
    };
    // P1 is the root of the tree but sits at the end of a branch: it turns about the branch point alone.
    const QPointF b0 = at(branch), q0 = at(p2);
    drag(at(p1), at(p1) + QPointF(0, 200));
    EXPECT_NEAR(QLineF(at(branch), b0).length(), 0.0, 0.2);
    EXPECT_NEAR(QLineF(at(p2), q0).length(), 0.0, 0.2);
    EXPECT_NEAR(QLineF(at(p1), at(branch)).length(), 300.0, 0.2);  // B1 is fixed
    EXPECT_EQ(doc.harness().segments[0].length, 300.0);
    // Free B1: the drag sets its length (whole millimetres, from the grid point the node was dropped on).
    scene->setSegmentsFixed({doc.harness().segments[0].id}, false);
    settle();
    ASSERT_FALSE(doc.harness().segments[0].fixed);
    const QPointF drop = at(p1) + QPointF(-100, 150);
    const QPointF snapped(std::round(drop.x() / 10) * 10, std::round(drop.y() / 10) * 10);
    drag(at(p1), drop);
    EXPECT_EQ(doc.harness().segments[0].length, std::round(QLineF(snapped, b0).length()));
    EXPECT_NE(doc.harness().segments[0].length, 300.0);
    EXPECT_NEAR(QLineF(at(branch), b0).length(), 0.0, 0.2);
    EXPECT_NEAR(QLineF(at(p2), q0).length(), 0.0, 0.2);
    doc.undo();  // one step
    EXPECT_EQ(doc.harness().segments[0].length, 300.0);
}

TEST(NET_19, HeatShrinkAndTiesAreDrawnDraggedAndDeletedOnTheLayout) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    w.selectStage(app::Stage::Layout);
    settle();
    auto* page = w.layoutPage();
    auto* scene = page->scene();
    auto& doc = *w.session().current();
    const core::Id b1 = doc.harness().segments[0].id;  // P1 -> branch, 300 mm, braided sleeve 20..280
    EXPECT_EQ(scene->bundlePartCount(), 1);            // the demo covering is drawn
    // Nothing selected: a hint, nothing added.
    w.selection().clear(nullptr);
    page->addBundlePartToSelection(layout::BundlePart::HeatShrink);
    EXPECT_EQ(doc.harness().coverings.size(), 1u);
    // Toolbar on the selected B1: a 40 mm heat-shrink sleeve in the middle, sized for the bundle over the braid.
    w.selection().set({b1}, nullptr);
    page->addBundlePartToSelection(layout::BundlePart::HeatShrink);
    settle();
    ASSERT_EQ(doc.harness().coverings.size(), 2u);
    const core::Covering hs = doc.harness().coverings.back();
    EXPECT_EQ(hs.start, 130.0);
    EXPECT_EQ(hs.end, 170.0);
    ASSERT_FALSE(hs.part.mpn.empty());
    auto part = w.session().library().resolve(hs.part);
    ASSERT_TRUE(part);
    EXPECT_GE(part->attributes.num("id_max_mm", 0.0), scene->diameterAt(b1, 130, 170) - 2 * part->attributes.num("wall_mm", 0.0) - 1e-9);
    // A cable tie where the segment is right-clicked (here: 250 mm from P1), sized from the library.
    auto tie = scene->addBundlePart(layout::BundlePart::Tie, b1, 250.0);
    settle();
    ASSERT_TRUE(tie);
    ASSERT_EQ(doc.harness().ties.size(), 1u);
    EXPECT_EQ(doc.harness().ties[0].position, 250.0);
    EXPECT_EQ(doc.harness().ties[0].part.mpn.rfind("MS3367-", 0), 0u);
    EXPECT_EQ(scene->bundlePartCount(), 3);
    EXPECT_EQ(page->tieTable()->rowCount(), 1);
    // Dragged along the segment: 250 -> 100 mm.
    const core::Point2 a = layout::flatten(doc.harness()).pos.at(doc.harness().segments[0].a);
    const core::Point2 b = layout::flatten(doc.harness()).pos.at(doc.harness().segments[0].b);
    auto along = [&](double mm) { return QPointF(a.x + (b.x - a.x) * mm / 300.0, a.y + (b.y - a.y) * mm / 300.0); };
    ASSERT_NE(scene->bundlePartItem(*tie), nullptr);
    auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons) {
        QGraphicsSceneMouseEvent ev(type);
        ev.setScenePos(at);
        ev.setScreenPos(at.toPoint());
        ev.setButtonDownScenePos(Qt::LeftButton, along(250));
        ev.setButton(type == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : Qt::LeftButton);
        ev.setButtons(buttons);
        ev.setAccepted(false);
        QApplication::sendEvent(scene, &ev);
    };
    send(QEvent::GraphicsSceneMousePress, along(250), Qt::LeftButton);
    send(QEvent::GraphicsSceneMouseMove, along(180), Qt::LeftButton);
    send(QEvent::GraphicsSceneMouseMove, along(100), Qt::LeftButton);
    send(QEvent::GraphicsSceneMouseRelease, along(100), Qt::NoButton);
    settle();
    EXPECT_NEAR(doc.harness().ties[0].position, 100.0, 1.0);
    EXPECT_TRUE(w.selection().contains(*tie));  // the press selected it
    // Delete works on the Layout stage (the action is on the page) and removes the selected tie only.
    bool deleteOnPage = false;
    for (QAction* act : page->actions()) deleteOnPage = deleteOnPage || act->shortcut() == QKeySequence(QKeySequence::Delete);
    EXPECT_TRUE(deleteOnPage);
    w.selection().set({*tie}, nullptr);
    w.deleteSelection();
    settle();
    EXPECT_TRUE(doc.harness().ties.empty());
    EXPECT_EQ(doc.harness().coverings.size(), 2u);
    EXPECT_EQ(scene->bundlePartCount(), 2);
    if (const QString out = qEnvironmentVariable("LVDH_LAYOUT_PARTS_SHOT"); !out.isEmpty()) {
        doc.undo();
        w.show();
        settle();
        page->zoomToFit();
        settle();
        w.grab().save(out);
    }
}

TEST(NET_08, TwoWiresBecomeAShieldedTwistedPairFromTheToolbar) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    auto& doc = *w.session().current();
    std::vector<core::Id> single;
    for (const core::Wire& x : doc.harness().wires)
        if (x.cable.empty()) single.push_back(x.id);
    ASSERT_GE(single.size(), 2u);
    QAction* make = nullptr;
    for (QAction* act : w.findChildren<QAction*>())
        if (act->text().contains("Twisted Pair")) make = act;
    ASSERT_NE(make, nullptr);
    app::NetlistScene* s = w.netlistScene();
    QList<QPair<QString, bool>> offered;
    s->setChooser([&](const QString&, const QList<QPair<QString, bool>>& options) {
        offered = options;
        for (int i = 0; i < options.size(); ++i)
            if (options[i].first == "Shielded twisted pair") return i;
        return -1;
    });
    w.selection().set({single[0]}, nullptr);  // one wire: a hint only
    make->trigger();
    EXPECT_TRUE(offered.isEmpty());
    const std::size_t cables = doc.harness().cables.size();
    w.selection().set({single[0], single[1]}, nullptr);
    make->trigger();
    settle();
    ASSERT_EQ(doc.harness().cables.size(), cables + 1);
    const core::Cable c = doc.harness().cables.back();
    EXPECT_EQ(c.kind, core::CableKind::TwistedPair);
    EXPECT_TRUE(c.shield.present);
    EXPECT_EQ(c.cores.size(), 2u);
    // Type and impedance in the properties (NET-08).
    w.selection().set({c.id}, nullptr);
    settle();
    auto* props = w.findChild<app::PropertiesPanel*>();
    EXPECT_EQ(props->cableKindCombo()->currentIndex(), static_cast<int>(core::CableKind::TwistedPair));
    props->impedanceEdit()->setText(QLocale().toString(120.0));
    emit props->impedanceEdit()->editingFinished();
    settle();
    EXPECT_EQ(doc.harness().cables.back().impedance, 120.0);
    props->cableKindCombo()->setCurrentIndex(static_cast<int>(core::CableKind::Twinax));
    emit props->cableKindCombo()->activated(static_cast<int>(core::CableKind::Twinax));
    settle();
    EXPECT_EQ(doc.harness().cables.back().kind, core::CableKind::Twinax);
    doc.undo();
    doc.undo();
    doc.undo();
    EXPECT_EQ(doc.harness().cables.size(), cables);  // each edit one step
}

TEST(R3D_01, Route3dStageLinksAndShowsAStepContext) {
    DemoCopy demo;
    // A small STEP assembly next to the project: Chassis { Base, Bracket }.
    namespace step = io::step_iges;
    auto base = geom::makeBox(400, 300, 10);
    auto bracket = geom::makeBox(60, 40, 80);
    ASSERT_TRUE(base && bracket);
    step::ImportedNode root;
    root.name = "Chassis";
    step::ImportedNode a;
    a.name = "Base";
    a.shape = *base;
    a.color = step::Color{0.55f, 0.6f, 0.68f, 1.0f};
    step::ImportedNode b;
    b.name = "Bracket";
    b.shape = *bracket;
    b.transform = geom::Transform::translation(50, 50, 10);
    b.color = step::Color{0.9f, 0.55f, 0.2f, 1.0f};
    root.children = {a, b};
    fs::create_directories(demo.dir() / "mech");
    const fs::path stepFile = demo.dir() / "mech" / "chassis.step";
    ASSERT_TRUE(step::exportStep(root, stepFile));

    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    w.show();
    w.selectStage(app::Stage::Route3d);
    settle();
    auto* page = w.route3dPage();
    auto& doc = *w.session().current();
    int loaded = 0;
    QObject::connect(page, &app::Route3dPage::contextLoaded, page, [&] { ++loaded; });
    page->importContext(QString::fromStdWString(stepFile.wstring()));
    ASSERT_TRUE(doc.harness().context);
    EXPECT_EQ(doc.harness().context->file, "../mech/chassis.step");  // relative to harnesses/W1.lvdhw
    EXPECT_EQ(doc.harness().context->sha256.size(), 64u);
    QElapsedTimer clock;
    clock.start();
    while (loaded == 0 && clock.elapsed() < 30000) {  // read on a worker thread (UI-06)
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    ASSERT_EQ(loaded, 1);
    ASSERT_NE(page->loaded(), nullptr);
    std::size_t contextInstances = 0;
    for (const auto& part : page->loaded()->parts) contextInstances += part.instances.size();
    EXPECT_EQ(contextInstances, 2u);  // the scene also holds the harness
    QTreeWidget* tree = page->tree();
    ASSERT_EQ(tree->topLevelItemCount(), 1);
    QTreeWidgetItem* top = tree->topLevelItem(0);
    ASSERT_EQ(top->childCount(), 2);
    // Hide the base from the tree: one undo step, kept in the file.
    QTreeWidgetItem* baseItem = top->child(0)->text(0) == "Base" ? top->child(0) : top->child(1);
    baseItem->setCheckState(0, Qt::Unchecked);
    settle();
    ASSERT_EQ(doc.harness().context->hidden, std::vector<std::string>{"Chassis/Base"});
    const int baseIndex = baseItem->data(0, Qt::UserRole).toInt();
    EXPECT_FALSE(page->loaded()->scene->instance(page->loaded()->parts[static_cast<std::size_t>(baseIndex)].instances.at(0)).visible);
    if (const QString out = qEnvironmentVariable("LVDH_ROUTE3D_SHOT"); !out.isEmpty()) {
        doc.undo();
        settle();
        page->viewport()->zoomToFit();
        settle();
        page->viewport()->grabFramebuffer().save(out);
        w.grab().save(QString(out).replace(".png", "_window.png"));
        doc.redo();
        settle();
    }
    doc.undo();
    settle();
    EXPECT_TRUE(doc.harness().context->hidden.empty());
    EXPECT_EQ(baseItem->checkState(0), Qt::Checked);
    // Saved and read back.
    ASSERT_TRUE(w.session().save());
    auto back = core::loadHarnessFile(demo.harnessFile());
    ASSERT_TRUE(back);
    ASSERT_TRUE(back->context);
    EXPECT_EQ(back->context->file, "../mech/chassis.step");
    // Remove: the view empties.
    page->removeContext();
    settle();
    EXPECT_FALSE(doc.harness().context);
    EXPECT_EQ(tree->topLevelItemCount(), 0);
}

namespace {

void viewMouse(QWidget* view, QEvent::Type type, QPointF pos, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    const Qt::MouseButton button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const Qt::MouseButtons buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(Qt::LeftButton);
    QMouseEvent ev(type, pos, view->mapToGlobal(pos), button, buttons, mods);
    QApplication::sendEvent(view, &ev);
}

void viewDrag(QWidget* view, QPointF from, QPointF to) {
    viewMouse(view, QEvent::MouseButtonPress, from);
    viewMouse(view, QEvent::MouseMove, (from + to) / 2);
    viewMouse(view, QEvent::MouseMove, to);
    viewMouse(view, QEvent::MouseButtonRelease, to);
    settle();
}

render::Vec3 v3(const core::Point3& p) {
    return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
}

}  // namespace

TEST(R3D_04, FourViewEditorDragsNodesAndPointsOnTwoAxes) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    w.show();
    w.selectStage(app::Stage::Route3d);
    settle();
    auto* page = w.route3dPage();
    auto& doc = *w.session().current();
    page->placeFromLayout();
    settle();
    const core::Id p1 = doc.harness().nodes[0].id, branch = doc.harness().nodes[2].id;
    ASSERT_TRUE(doc.harness().nodes[0].position3d);
    for (auto v : {app::Route3dPage::Top, app::Route3dPage::Front, app::Route3dPage::Right, app::Route3dPage::Free})
        page->viewport(v)->zoomToFit();
    settle();

    // Top view: P1 moves in X and Y only (B1 made free, so it follows the mouse).
    ASSERT_TRUE(layout::setSegmentsFixed(doc, {doc.harness().segments[0].id}, false));
    app::Viewport3d* top = page->viewport(app::Route3dPage::Top);
    core::Point3 before = *doc.harness().nodes[0].position3d;
    auto px = top->toPixel(v3(before));
    ASSERT_TRUE(px);
    const double wpp = top->worldPerPixel();
    viewDrag(top, *px, *px + QPointF(60, 0));
    core::Point3 after = *doc.harness().nodes[0].position3d;
    EXPECT_NEAR(after.x, before.x + 60 * wpp, 1.0);
    EXPECT_NEAR(after.y, before.y, 1.0);
    EXPECT_EQ(after.z, before.z);
    EXPECT_TRUE(w.selection().contains(p1));

    // Front view: P1 goes up (Z); Y stays.
    app::Viewport3d* front = page->viewport(app::Route3dPage::Front);
    before = after;
    px = front->toPixel(v3(before));
    ASSERT_TRUE(px);
    viewDrag(front, *px, *px + QPointF(0, -40));
    after = *doc.harness().nodes[0].position3d;
    EXPECT_NEAR(after.z, before.z + 40 * front->worldPerPixel(), 1.0);
    EXPECT_EQ(after.y, before.y);
    doc.undo();  // one step per drag
    EXPECT_EQ(*doc.harness().nodes[0].position3d, before);

    // Double click on B2 in the top view adds a control point; Delete removes it.
    const core::Id b2 = doc.harness().segments[1].id;
    const auto& path = page->placement().path.at(b2);
    const auto a = top->toPixel(v3(path.front())), b = top->toPixel(v3(path.back()));
    ASSERT_TRUE(a && b);
    viewMouse(top, QEvent::MouseButtonPress, (*a + *b) / 2);
    viewMouse(top, QEvent::MouseButtonRelease, (*a + *b) / 2);
    viewMouse(top, QEvent::MouseButtonDblClick, (*a + *b) / 2);
    viewMouse(top, QEvent::MouseButtonRelease, (*a + *b) / 2);
    settle();
    ASSERT_EQ(doc.harness().segments[1].path3d.size(), 1u);
    EXPECT_EQ(page->activeSegment(), std::optional<core::Id>(b2));
    EXPECT_EQ(page->activePoint(), 0);
    // Drag the point up in the front view: the fixed 150 mm segment is already straight, it cannot get longer.
    const core::Point3 cp = doc.harness().segments[1].path3d[0];
    px = front->toPixel(v3(cp));
    ASSERT_TRUE(px);
    viewDrag(front, *px, *px + QPointF(0, -80));
    EXPECT_LT(doc.harness().segments[1].path3d[0].z, cp.z + 1);
    EXPECT_EQ(doc.harness().segments[1].length, 150.0);
    EXPECT_TRUE(page->lengthNotes()->text().isEmpty());
    // Typed higher, the point is taken as it is and the fixed length that no longer matches is listed.
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b2, {{cp.x, cp.y, cp.z + 80}}, &w.session().library()));
    settle();
    EXPECT_FALSE(page->lengthNotes()->text().isEmpty());
    // R3D-12: the panel gives the radius of the bend at the selected point against the minimum.
    auto* bend = page->findChild<QLabel*>("bendInfo");
    ASSERT_TRUE(bend);
    EXPECT_TRUE(bend->text().contains(app::Route3dPage::tr("Bend: radius %1 mm (minimum %2 mm).").section(' ', 0, 1)))
        << bend->text().toStdString();
    w.selectStage(app::Stage::Route3d);
    w.deleteSelection();
    settle();
    EXPECT_TRUE(doc.harness().segments[1].path3d.empty());
    EXPECT_EQ(doc.harness().nodes.size(), 4u);  // nothing else deleted (with the node SP1 got on opening the stage)

    // Typed coordinates of the branch point.
    w.selection().set({branch}, nullptr);
    settle();
    auto* x = page->findChild<QDoubleSpinBox*>("coordX");
    auto* z = page->findChild<QDoubleSpinBox*>("coordZ");
    ASSERT_TRUE(x && z && x->isEnabled());
    x->setValue(123.0);
    z->setValue(45.5);
    for (QPushButton* bt : page->findChildren<QPushButton*>())
        if (bt->text() == app::Route3dPage::tr("Apply")) bt->click();
    settle();
    ASSERT_TRUE(doc.harness().nodes[2].position3d);
    EXPECT_EQ(doc.harness().nodes[2].position3d->x, 123.0);
    EXPECT_EQ(doc.harness().nodes[2].position3d->z, 45.5);
}

TEST(R3D_02, CtrlClickPutsTheSelectedNodeOnTheContext) {
    DemoCopy demo;
    namespace step = io::step_iges;
    auto plate = geom::makeBox(300, 300, 100, {1000, 1000, -100});  // top face at Z = 0, away from the harness
    ASSERT_TRUE(plate);
    step::ImportedNode root;
    root.name = "Plate";
    root.shape = *plate;
    const fs::path stepFile = demo.dir() / "plate.step";
    ASSERT_TRUE(step::exportStep(root, stepFile));
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    w.show();
    w.selectStage(app::Stage::Route3d);
    settle();
    auto* page = w.route3dPage();
    auto& doc = *w.session().current();
    int loaded = 0;
    QObject::connect(page, &app::Route3dPage::contextLoaded, page, [&] { ++loaded; });
    page->importContext(QString::fromStdWString(stepFile.wstring()));
    QElapsedTimer clock;
    clock.start();
    while (loaded == 0 && clock.elapsed() < 30000) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    ASSERT_EQ(loaded, 1);
    settle();
    app::Viewport3d* view = page->viewport(app::Route3dPage::Free);
    view->zoomToFit();
    const core::Id p2 = doc.harness().nodes[1].id;
    w.selection().set({p2}, nullptr);
    settle();
    const auto px = view->toPixel({1150, 1150, 0});
    ASSERT_TRUE(px);
    viewMouse(view, QEvent::MouseButtonPress, *px, Qt::ControlModifier);
    viewMouse(view, QEvent::MouseButtonRelease, *px, Qt::ControlModifier);
    settle();
    ASSERT_TRUE(doc.harness().nodes[1].position3d);
    EXPECT_NEAR(doc.harness().nodes[1].position3d->x, 1150, 3);
    EXPECT_NEAR(doc.harness().nodes[1].position3d->y, 1150, 3);
    EXPECT_NEAR(doc.harness().nodes[1].position3d->z, 0, 0.2);
    // The connector turns to the face: its rear points out of the plate (+Z), shown in the axis box.
    ASSERT_TRUE(doc.harness().nodes[1].axis3d);
    EXPECT_NEAR(doc.harness().nodes[1].axis3d->z, 1.0, 1e-6);
    EXPECT_EQ(page->axisCombo()->currentIndex(), 5);  // +Z
    page->axisCombo()->setCurrentIndex(0);
    emit page->axisCombo()->activated(0);  // Automatic
    settle();
    EXPECT_FALSE(doc.harness().nodes[1].axis3d);
    doc.undo();
    EXPECT_TRUE(doc.harness().nodes[1].axis3d);
    // Ctrl+Shift+click 120 mm towards -Y on the plate: the key turns to point there (axis +Z: key up is +Y, half a
    // turn about +Z brings it to -Y); the connector stays where it is.
    settle();
    const core::Point3 at = *doc.harness().nodes[1].position3d;
    const auto towards = view->toPixel({static_cast<float>(at.x), static_cast<float>(at.y - 120), 0});
    ASSERT_TRUE(towards);
    QString said;
    auto conn = QObject::connect(page, &app::Route3dPage::message, page, [&](const QString& m) { said = m; });
    viewMouse(view, QEvent::MouseButtonPress, *towards, Qt::ControlModifier | Qt::ShiftModifier);
    viewMouse(view, QEvent::MouseButtonRelease, *towards, Qt::ControlModifier | Qt::ShiftModifier);
    settle();
    QObject::disconnect(conn);
    ASSERT_TRUE(doc.harness().nodes[1].roll3d) << said.toStdString() << " sel " << w.selection().ids().size();
    EXPECT_NEAR(*doc.harness().nodes[1].roll3d, 180.0, 0.5);
    EXPECT_EQ(*doc.harness().nodes[1].position3d, at);
    doc.undo();

    // R3D-09: B2 now runs along the top face of the plate to P2: reported, on a worker thread.
    page->placeFromLayout();
    settle();
    int checked = -1;
    QObject::connect(page, &app::Route3dPage::interferenceChecked, page, [&](int n) { checked = n; });
    page->checkInterference();
    clock.restart();
    while (checked < 0 && clock.elapsed() < 30000) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    EXPECT_GE(checked, 1);
    ASSERT_GE(page->interferenceList()->count(), 1);
    // (B1 too: its free end was placed beside the node on the plate, at the same height.)
    bool b2 = false;
    for (int i = 0; i < page->interferenceList()->count(); ++i) {
        const QString text = page->interferenceList()->item(i)->text();
        b2 = b2 || (text.contains("B2") && text.contains("Plate"));
    }
    EXPECT_TRUE(b2);

    // R3D-07: a clamp on the selected B1, in the middle of its path, sized for the bundle; Delete removes it.
    w.selection().set({doc.harness().segments[0].id}, nullptr);
    settle();
    page->addRoutingAid(layout::BundlePart::Clamp);
    settle();
    ASSERT_EQ(doc.harness().aids.size(), 1u);
    EXPECT_EQ(doc.harness().aids[0].part.mpn.rfind("MS21919", 0), 0u);
    EXPECT_EQ(doc.harness().segments[0].path3d.size(), 1u);
    EXPECT_TRUE(w.selection().contains(doc.harness().aids[0].id));
    EXPECT_EQ(page->activePoint(), 0);  // its control point, to drag it
    w.deleteSelection();
    settle();
    EXPECT_TRUE(doc.harness().aids.empty());
    EXPECT_EQ(doc.harness().segments[0].path3d.size(), 1u);  // the point stays
    // STP-01..04 from the page: written on a worker thread, with the context.
    int exported = 0;
    bool ok = false;
    QObject::connect(page, &app::Route3dPage::exported, page, [&](bool r) {
        ++exported;
        ok = r;
    });
    const fs::path stepOut = demo.dir() / "w1_out.step";
    page->exportStep(QString::fromStdWString(stepOut.wstring()), true);
    clock.restart();
    while (exported == 0 && clock.elapsed() < 60000) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    ASSERT_EQ(exported, 1);
    EXPECT_TRUE(ok);
    EXPECT_GT(fs::file_size(stepOut), 1000u);
    // Not a check: the window with the four views in $LVDH_ROUTE3D_EDITOR_SHOT (needs a real GPU platform).
    if (const QString out = qEnvironmentVariable("LVDH_ROUTE3D_EDITOR_SHOT"); !out.isEmpty()) {
        page->placeFromLayout();
        settle();
        const auto& b1 = page->placement().path.at(doc.harness().segments[0].id);
        const core::Point3 mid{(b1.front().x + b1.back().x) / 2, (b1.front().y + b1.back().y) / 2, 150};
        ASSERT_TRUE(route3d::setSegmentPath3d(doc, doc.harness().segments[0].id, {mid}));
        w.selection().set({doc.harness().segments[0].id}, nullptr);
        settle();
        page->addRoutingAid(layout::BundlePart::Clamp);
        settle();
        for (auto v : {app::Route3dPage::Top, app::Route3dPage::Front, app::Route3dPage::Right, app::Route3dPage::Free})
            page->viewport(v)->zoomToFit();
        settle();
        w.grab().save(out);  // the window grab composes the 3D views correctly at any device pixel ratio
    }
}

TEST(FRM_07, FormboardStageAndPdf) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    auto& doc = *w.session().current();
    layout::ensureTerminationNodes(doc);
    ASSERT_TRUE(layout::addSegment(doc, doc.harness().nodes[2].id, doc.harness().nodes.back().id, 80));
    settle();
    w.selectStage(app::Stage::Formboard);
    settle();
    const formboard::Board b = formboard::build(doc.harness(), &w.session().library());
    ASSERT_TRUE(b.fits);
    const fs::path dir = fs::temp_directory_path() / ("lvdh_fb_" + core::newUuid());
    fs::create_directories(dir);
    auto tiled = app::exportBoardPdf(b, "W1", QString::fromStdWString((dir / "tiled.pdf").wstring()), QPageSize(QPageSize::A4));
    ASSERT_TRUE(tiled) << tiled.error().message;
    EXPECT_GE(*tiled, 6);  // 1200 x 600 mm on A4 landscape: at least 5 x 3 tiles
    auto sheet = app::exportBoardPdf(b, "W1", QString::fromStdWString((dir / "sheet.pdf").wstring()), std::nullopt);
    ASSERT_TRUE(sheet);
    EXPECT_EQ(*sheet, 1);
    EXPECT_GT(fs::file_size(dir / "sheet.pdf"), 1000u);
    fs::remove_all(dir);
    if (const QString out = qEnvironmentVariable("LVDH_FORMBOARD_SHOT"); !out.isEmpty()) {
        w.show();
        settle();
        w.formboardPage()->zoomToFit();
        settle();
        w.grab().save(out);
        QImage img(1200 * 2, 600 * 2, QImage::Format_RGB32);
        QPainter p(&img);
        p.scale(2, 2);
        app::paintBoard(p, b, "W1  Power and data harness");
        p.end();
        img.save(QString(out).replace(".png", "_board.png"));
    }
}

TEST(NET_12, InlineComponentOnCanvasAndProperties) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto& doc = *w.session().current();
    w.addComponent(core::ComponentKind::Diode);
    settle();
    ASSERT_EQ(doc.harness().components.size(), 1u);
    const core::Id d1 = doc.harness().components[0].id;
    EXPECT_TRUE(w.netlistScene()->blockPosition(d1).has_value());
    // The table accepts "D1.A" as a wire end.
    ASSERT_TRUE(core::ops::connect(doc, doc.harness().wires[0].id, false, *core::parseEndpoint(doc.harness(), "D1.A")));
    settle();
    // Properties: the new component is selected; change kind, value and part.
    auto* props = w.findChild<app::PropertiesPanel*>();
    ASSERT_NE(props, nullptr);
    EXPECT_EQ(props->terminationName()->text(), "D1");
    EXPECT_TRUE(props->terminationValue()->isVisibleTo(props));
    props->terminationValue()->setText("1N4148");
    emit props->terminationValue()->editingFinished();
    props->terminationKind()->setCurrentIndex(2);  // fuse
    emit props->terminationKind()->activated(2);
    settle();
    const core::Component& c = doc.harness().components[0];
    EXPECT_EQ(c.value, "1N4148");
    EXPECT_EQ(c.kind, core::ComponentKind::Fuse);
    EXPECT_EQ(core::endpointText(doc.harness(), doc.harness().wires[0].to), "D1.1");  // pin renamed with the kind
    // A splice shows the same editor, without the value row.
    w.selection().set({doc.harness().splices[0].id}, nullptr);
    settle();
    EXPECT_EQ(props->terminationName()->text(), "SP1");
    EXPECT_FALSE(props->terminationValue()->isVisibleTo(props));
    if (const QString out = qEnvironmentVariable("LVDH_COMPONENT_SHOT"); !out.isEmpty()) {
        w.selection().set({d1}, nullptr);
        w.show();
        settle();
        w.grab().save(out);
        const QRectF r = w.netlistScene()->itemsBoundingRect().adjusted(-10, -10, 10, 10);
        QImage img((r.size() * 1.5).toSize(), QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        w.netlistScene()->render(&p, QRectF(QPointF(0, 0), r.size() * 1.5), r);
        p.end();
        img.save(QString(out).replace(".png", "_scene.png"));
    }
}

TEST(CHK_11, WaiverFromTheProblemsTab) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    auto& doc = *w.session().current();
    core::Wire bad = doc.harness().wires[0];
    bad.length = 0;  // CHK-08 warning on W1
    ASSERT_TRUE(core::ops::updateWire(doc, bad));
    w.problemsModel()->recheckNow();
    const int before = w.problemsModel()->warnings();
    const core::Issue* issue = nullptr;
    for (int r = 0; r < w.problemsModel()->rowCount(); ++r)
        if (const core::Issue* i = w.problemsModel()->issue(r); i->code == "CHK-08" && i->object == bad.id) issue = i;
    ASSERT_NE(issue, nullptr);
    const core::Issue copy = *issue;
    EXPECT_FALSE(w.waiveProblem(copy, " "));
    ASSERT_TRUE(w.waiveProblem(copy, "length set at assembly"));
    w.problemsModel()->recheckNow();
    EXPECT_EQ(w.problemsModel()->warnings(), before - 1);
    // The waived row is last and says why.
    const int last = w.problemsModel()->rowCount() - 1;
    EXPECT_EQ(w.problemsModel()->data(w.problemsModel()->index(last, app::ProblemsModel::Severity), Qt::DisplayRole).toString(), "Waived");
    EXPECT_TRUE(w.problemsModel()->data(w.problemsModel()->index(last, app::ProblemsModel::Message), Qt::DisplayRole).toString()
                    .contains("length set at assembly"));
    EXPECT_EQ(doc.harness().waivers[0].author, "LVD");
}

TEST(PRJ_05, UnitsMatesSystemViewCompareAndProjectBom) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto& doc = *w.session().current();
    // Units dialog: a new unit with one connector, applied to the project.
    {
        app::UnitsDialog dlg(w.session(), &w);
        dlg.addUnit();
        dlg.addConnector();
        dlg.connectorTable()->item(0, 1)->setText("DB-25P");
        // Pin signals: the table lists the 25 cavities of the part plus a free row.
        dlg.selectConnector(0);
        ASSERT_EQ(dlg.pinTable()->rowCount(), 26);
        dlg.pinTable()->item(0, 1)->setText("28V");
        EXPECT_EQ(dlg.units()[2].connectors[0].pins, (std::vector<core::UnitPin>{{"1", "28V"}}));
        ASSERT_EQ(dlg.units().size(), 3u);
        EXPECT_EQ(dlg.units()[2].refdes, "A3");
        EXPECT_EQ(dlg.units()[2].connectors[0].part.mpn, "DB-25P");
        ASSERT_TRUE(w.session().setUnits(dlg.units()));
    }
    EXPECT_TRUE(w.session().modified());
    ASSERT_EQ(w.session().project()->units.size(), 3u);
    // Mates with: P1 to the new A3.J1 (DB-25P against DE-9S: the mating check reports it).
    w.selection().set({doc.harness().connectors[0].id}, nullptr);
    settle();
    auto* props = w.findChild<app::PropertiesPanel*>();
    QComboBox* mate = props->mateCombo();
    ASSERT_EQ(mate->count(), 4);  // (none) + 3 unit connectors
    const int a3 = mate->findText("A3.J1", Qt::MatchStartsWith);
    ASSERT_GE(a3, 0);
    mate->setCurrentIndex(a3);
    emit mate->activated(a3);
    settle();
    EXPECT_EQ(doc.harness().connectors[0].mate.unit, w.session().project()->units[2].id);
    w.problemsModel()->recheckNow();
    bool mating = false;
    for (int r = 0; r < w.problemsModel()->rowCount(); ++r) mating = mating || w.problemsModel()->issue(r)->code == "CHK-05";
    EXPECT_TRUE(mating);
    // System view: A1.J1 is now free, P1 is on A3.J1 with problems.
    app::SystemViewDialog sys(w.session(), &w);
    ASSERT_EQ(sys.table()->rowCount(), 3);
    bool flagged = false;
    for (const checks::Connection& c : sys.connections()) flagged = flagged || (c.unit == "A3" && !c.problems.empty());
    EXPECT_TRUE(flagged);
    if (const QString out = qEnvironmentVariable("LVDH_SYSTEM_SHOT"); !out.isEmpty()) {
        sys.show();
        settle();
        sys.grab().save(out);
    }
    // Compare with the file on disk: P1's mate changed.
    auto diffs = w.compareWith(demo.dir() / "harnesses" / "W1.lvdhw");
    ASSERT_TRUE(diffs) << diffs.error().message;
    ASSERT_EQ(diffs->size(), 1u);
    EXPECT_EQ((*diffs)[0].detail, "mate");
    // BOM page: purchasing template, then the whole project.
    w.selectStage(app::Stage::Bom);
    settle();
    ASSERT_TRUE(w.bomPage()->selectTemplate("purchasing"));
    EXPECT_EQ(w.bomPage()->currentSheet().headers.front(), "Internal P/N");
    w.bomPage()->setProjectScope(true);
    EXPECT_EQ(w.bomPage()->currentSheet().headers.back(), "Total");
    const fs::path json = demo.dir() / "bom.json";
    ASSERT_TRUE(w.bomPage()->exportFile(QString::fromStdWString(json.wstring())));
    EXPECT_GT(fs::file_size(json), 100u);
    // The template choice is remembered in the settings: leave the default for the other tests.
    w.bomPage()->setProjectScope(false);
    EXPECT_TRUE(w.bomPage()->selectTemplate("engineering"));
}

TEST(DRW_07, ArrangeTheAssemblySheet) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto& doc = *w.session().current();
    app::DrawingSet& drawing = w.drawingsPage()->drawing();
    const QPageSize a3(QPageSize::A3);
    app::ArrangeSheetDialog dlg(w.session(), drawing, a3, &w);
    // Harness, BOM, notes and the face views of P1 and P2.
    EXPECT_EQ(dlg.frameCount(), 5);
    auto box = [&](const std::string& view) {
        for (const auto& v : drawing.assemblyViews(drawing.plan(a3), a3))
            if (v.view == view) return v.rect;
        return QRectF();
    };
    const QRectF bomBefore = box("bom");
    // Move the BOM under the harness view and P1's face view to the top-left corner.
    ASSERT_TRUE(dlg.moveView("bom", QPointF(20, 200)));
    const std::string faceP1 = "face:" + doc.harness().connectors[0].id;
    ASSERT_TRUE(dlg.moveView(faceP1, QPointF(15, 25)));
    EXPECT_EQ(box("bom").topLeft(), QPointF(20, 200));
    EXPECT_EQ(box(faceP1).topLeft(), QPointF(15, 25));
    EXPECT_NE(box("bom"), bomBefore);
    // The notes follow the BOM while they have no placement of their own.
    EXPECT_NEAR(box("notes").left(), 20, 1e-9);
    // Regeneration after a design change keeps the placement.
    core::Wire wire = doc.harness().wires[0];
    wire.length = 500;
    ASSERT_TRUE(core::ops::updateWire(doc, wire));
    EXPECT_EQ(box("bom").topLeft(), QPointF(20, 200));
    // Resize the harness view; a box dropped off the sheet is pulled back inside the frame.
    ASSERT_TRUE(dlg.moveView("harness", QPointF(15, 25), QSizeF(180, 120)));
    EXPECT_EQ(box("harness").size(), QSizeF(180, 120));
    ASSERT_TRUE(dlg.moveView("notes", QPointF(415, 290)));
    EXPECT_LE(box("notes").right(), 420 - 10);
    EXPECT_LE(box("notes").bottom(), 297 - 10 - 32);  // above the title block
    if (const QString out = qEnvironmentVariable("LVDH_ARRANGE_SHOT"); !out.isEmpty()) {
        dlg.resize(1200, 860);
        dlg.show();
        dlg.rebuild();
        settle();
        dlg.grab().save(out);
    }
    // Reset: back to the automatic layout, as one undo step.
    core::ops::resetSheetLayout(doc, "assembly");
    EXPECT_EQ(box("bom"), bomBefore);
}

TEST(NET_07, ShieldTerminationsInTheProperties) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    auto& doc = *w.session().current();
    const core::Id c1 = doc.harness().cables[0].id;
    w.selection().set({c1}, nullptr);
    settle();
    auto* props = w.findChild<app::PropertiesPanel*>();
    // The demo: end A pigtail to P1.5, end B floating.
    EXPECT_TRUE(props->shieldBox()->isChecked());
    EXPECT_EQ(props->shieldTermination(0)->currentIndex(), 1);
    EXPECT_EQ(props->shieldDrain(0)->text(), "P1.5");
    EXPECT_FALSE(props->shieldDrain(1)->isEnabled());
    // End B: pigtail to P2.5.
    props->shieldTermination(1)->setCurrentIndex(1);
    props->shieldDrain(1)->setText("P2.5");
    emit props->shieldDrain(1)->editingFinished();
    settle();
    const core::Cable& c = *core::findById(doc.harness().cables, c1);
    EXPECT_EQ(c.shield.b.termination, core::ShieldTermination::Pigtail);
    EXPECT_EQ(core::endpointText(doc.harness(), c.shield.b.to), "P2.5");
    // A wrong drain endpoint is refused; a band clears the drain.
    props->shieldDrain(1)->setText("P9.9");
    emit props->shieldDrain(1)->editingFinished();
    settle();
    EXPECT_EQ(core::endpointText(doc.harness(), core::findById(doc.harness().cables, c1)->shield.b.to), "P2.5");
    props->shieldTermination(0)->setCurrentIndex(3);
    emit props->shieldTermination(0)->activated(3);
    settle();
    EXPECT_EQ(core::findById(doc.harness().cables, c1)->shield.a.termination, core::ShieldTermination::Band);
    EXPECT_TRUE(core::findById(doc.harness().cables, c1)->shield.a.to.isOpen());
    doc.undo();
    EXPECT_EQ(core::endpointText(doc.harness(), core::findById(doc.harness().cables, c1)->shield.a.to), "P1.5");
}

TEST(LBL_06, LabelsStageExports) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    auto& doc = *w.session().current();
    core::LabelSettings rules = doc.harness().labelRules;
    rules.wireMarker.enabled = true;
    rules.connectorFlag.enabled = true;
    rules.connectorFlag.barcode = core::BarcodeKind::Code128;
    ASSERT_TRUE(label::setRules(doc, rules));
    w.selectStage(app::Stage::Labels);
    settle();
    app::LabelsPage* page = w.labelsPage();
    // Identification label on the selected segment B2.
    w.selection().set({doc.harness().segments[1].id}, nullptr);
    page->addLabel(core::LabelKind::Identification);
    settle();
    ASSERT_EQ(doc.harness().labels.size(), 1u);
    EXPECT_EQ(doc.harness().labels[0].position, 75.0);  // middle of B2
    // 1 identification + 2 flags + 10 wire markers.
    EXPECT_EQ(page->instanceTable()->rowCount(), 13);
    ASSERT_EQ(page->labelTable()->rowCount(), 1);
    // Edit the position in the table; out of the segment is refused.
    page->labelTable()->item(0, 2)->setText(QLocale().toString(40.0));
    settle();
    EXPECT_EQ(doc.harness().labels[0].position, 40.0);
    page->labelTable()->item(0, 2)->setText(QLocale().toString(400.0));
    settle();
    EXPECT_EQ(doc.harness().labels[0].position, 40.0);
    // Exports with serial numbers.
    page->setSerials("SN0099", 2);
    const fs::path dir = fs::temp_directory_path() / ("lvdh_lbl_" + core::newUuid());
    fs::create_directories(dir);
    ASSERT_TRUE(page->exportPrinterTable(QString::fromStdWString((dir / "labels.csv").wstring())));
    auto rows = table::readRowsFile(dir / "labels.csv");
    ASSERT_TRUE(rows);
    ASSERT_EQ(rows->size(), 1u + 13u * 2u);
    EXPECT_EQ((*rows)[14][0], "SN0100");
    auto list = page->instancesForExport();
    ASSERT_TRUE(list);
    auto pdf = app::exportLabelSheetPdf(*list, QString::fromStdWString((dir / "labels.pdf").wstring()), "W1");
    ASSERT_TRUE(pdf) << pdf.error().message;
    EXPECT_GE(*pdf, 1);
    EXPECT_GT(fs::file_size(dir / "labels.pdf"), 2000u);
    fs::remove_all(dir);
    // Label positions reach the formboard; Delete on the Labels stage removes the selected label.
    EXPECT_FALSE(formboard::build(doc.harness(), &w.session().library()).labels.empty());
    w.selection().set({doc.harness().labels[0].id}, nullptr);
    w.deleteSelection();
    EXPECT_TRUE(doc.harness().labels.empty());
    EXPECT_EQ(doc.harness().segments.size(), 2u);
    if (const QString out = qEnvironmentVariable("LVDH_LABELS_SHOT"); !out.isEmpty()) {
        doc.undo();
        w.show();
        settle();
        w.grab().save(out);
        QImage img(260 * 4, 60 * 4, QImage::Format_RGB32);
        img.fill(Qt::lightGray);
        QPainter p(&img);
        auto all = label::derive(doc.harness(), &w.session().library(), {"SN0001", "2026-11-25"});
        double x = 2;
        for (const label::Instance& in : {all[0], all[1], all[3]}) {
            app::paintLabel(p, QRectF(x * 4, 2 * 4, in.width * 4, in.height * 4), 4, in);
            x += in.width + 4;
        }
        p.end();
        img.save(QString(out).replace(".png", "_labels.png"));
    }
}

TEST(UI_04, ItalianCatalogue) {
    QTranslator it;
    ASSERT_TRUE(it.load(QLocale(QLocale::Italian), "lvdharness", "_", ":/i18n"));
    QCoreApplication::installTranslator(&it);
    {
        MainWindow w;
        bool found = false;
        for (QAction* a : w.menuBar()->actions())
            if (a->text() == "&Cablaggio") found = true;  // "&Harness"
        EXPECT_TRUE(found);
        EXPECT_EQ(QCoreApplication::translate("lvd::app::WireTableModel", "From"), "Da");
        EXPECT_EQ(QCoreApplication::translate("lvd::app::MainWindow", "%n wire(s)", nullptr, 3), "3 fili");
        if (const QString out = qEnvironmentVariable("LVDH_SCREENSHOT_IT"); !out.isEmpty()) {
            DemoCopy demo;
            w.resize(1500, 900);
            w.show();
            ASSERT_TRUE(w.openFile(demo.project(), false));
            settle();
            w.selection().set({w.session().current()->harness().connectors[0].id}, nullptr);
            w.problemsModel()->recheckNow();
            settle();
            w.grab().save(out);
        }
    }
    QCoreApplication::removeTranslator(&it);
}

// Not a check: writes a picture of the main window with the demo project to $LVDH_SCREENSHOT (for reviews).
// ---- netlist pins and colours (NET-02, NET-05) ----------------------------------------------------------------

namespace {

void sceneMouse(QGraphicsScene* s, QEvent::Type type, QPointF pos, Qt::MouseButtons buttons,
                Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QGraphicsSceneMouseEvent ev(type);
    ev.setScenePos(pos);
    ev.setScreenPos(pos.toPoint());
    ev.setButtonDownScenePos(Qt::LeftButton, pos);
    ev.setButton(type == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : Qt::LeftButton);
    ev.setButtons(buttons);
    ev.setModifiers(mods);
    ev.setAccepted(false);
    QApplication::sendEvent(s, &ev);
}

// The pin of a cavity on the given side (right = larger x of the two pins of the row).
std::optional<app::NetlistScene::Pin> cavityPin(const app::NetlistScene& s, const core::Id& connector,
                                                const std::string& cavity, bool right) {
    std::optional<app::NetlistScene::Pin> found;
    for (const auto& p : s.pins())
        if (p.endpoint == core::Endpoint::atCavity(connector, cavity))
            if (!found || (right ? p.pos.x() > found->pos.x() : p.pos.x() < found->pos.x())) found = p;
    return found;
}

// A free cavity of a connector that has a pin.
std::string freeCavity(const app::NetlistScene& s, const core::Id& connector) {
    for (const auto& p : s.pins())
        if (!p.wired && p.endpoint.kind == core::Endpoint::Kind::Cavity && p.endpoint.target == connector) return p.endpoint.cavity;
    return {};
}

}  // namespace

TEST(NET_02, DragFromPinSnapsToTheNearestPin) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    s->setWireTool(true);  // pins draw wires only with the wire tool
    auto* doc = w.session().current();
    const core::Id p1 = doc->harness().connectors[0].id, p2 = doc->harness().connectors[1].id;
    const std::string c1 = freeCavity(*s, p1), c2 = freeCavity(*s, p2);
    ASSERT_FALSE(c1.empty());
    ASSERT_FALSE(c2.empty());
    const auto from = cavityPin(*s, p1, c1, true);
    const auto to = cavityPin(*s, p2, c2, false);
    ASSERT_TRUE(from && to);
    const std::size_t wires = doc->harness().wires.size(), undo = doc->undoCount();

    sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton);
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::Pending);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, (from->pos + to->pos) / 2, Qt::LeftButton);
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::Dragging);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, to->pos + QPointF(9, 7), Qt::NoButton);  // 11 px off: snaps
    ASSERT_EQ(doc->harness().wires.size(), wires + 1);
    EXPECT_EQ(doc->undoCount(), undo + 1);
    const core::Wire& added = doc->harness().wires.back();
    EXPECT_EQ(added.from, core::Endpoint::atCavity(p1, c1));
    EXPECT_EQ(added.to, core::Endpoint::atCavity(p2, c2));
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::None);

    // Released on empty canvas far from any pin: nothing is added.
    sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, from->pos + QPointF(0, 2000), Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, from->pos + QPointF(0, 2000), Qt::NoButton);
    EXPECT_EQ(doc->harness().wires.size(), wires + 1);
}

TEST(NET_02, ClickClickConnectsAndEscapeCancels) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    s->setWireTool(true);  // pins draw wires only with the wire tool
    auto* doc = w.session().current();
    const core::Id p1 = doc->harness().connectors[0].id, p2 = doc->harness().connectors[1].id;
    const auto from = cavityPin(*s, p1, freeCavity(*s, p1), true);
    const auto to = cavityPin(*s, p2, freeCavity(*s, p2), false);
    ASSERT_TRUE(from && to);
    const std::size_t wires = doc->harness().wires.size();

    sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, from->pos, Qt::NoButton);
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::Clicking);
    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(s, &esc);
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::None);
    EXPECT_EQ(doc->harness().wires.size(), wires);

    sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, from->pos, Qt::NoButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, to->pos, Qt::NoButton);
    sceneMouse(s, QEvent::GraphicsSceneMousePress, to->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, to->pos, Qt::NoButton);
    ASSERT_EQ(doc->harness().wires.size(), wires + 1);
    EXPECT_EQ(doc->harness().wires.back().to, to->endpoint);
}

TEST(NET_02, CtrlDragMovesTheWireEnds) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Wire w1 = doc->harness().wires[0];  // P1.1 -> P2.1
    ASSERT_EQ(w1.from.kind, core::Endpoint::Kind::Cavity);
    const core::Id p1 = w1.from.target;
    const auto from = cavityPin(*s, p1, w1.from.cavity, true);
    const std::string spare = freeCavity(*s, p1);
    const auto to = cavityPin(*s, p1, spare, true);
    ASSERT_TRUE(from && to && from->wired);
    const std::size_t wires = doc->harness().wires.size(), undo = doc->undoCount();

    sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton, Qt::ControlModifier);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, to->pos, Qt::LeftButton, Qt::ControlModifier);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, to->pos, Qt::NoButton, Qt::ControlModifier);
    EXPECT_EQ(doc->harness().wires.size(), wires);
    EXPECT_EQ(doc->undoCount(), undo + 1);
    const core::Wire* moved = core::findById(doc->harness().wires, w1.id);
    ASSERT_NE(moved, nullptr);
    EXPECT_EQ(moved->from, core::Endpoint::atCavity(p1, spare));
    EXPECT_EQ(moved->to, w1.to);
}

TEST(NET_06, ReleasingOnAWireAddsASplice) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    s->setWireTool(true);  // pins draw wires only with the wire tool
    auto* doc = w.session().current();
    const core::Harness before = doc->harness();
    const core::Wire w1 = before.wires[0];  // P1.1 -> P2.1
    const core::Id p2 = before.connectors[1].id;
    const auto from = cavityPin(*s, p2, freeCavity(*s, p2), true);
    // A point on W1 clear of every pin: a pin within the snap radius (20 screen pixels) wins over the wire.
    const double scale = s->views().isEmpty() ? 1.0 : std::max(0.05, s->views().first()->transform().m11());
    std::optional<QPointF> mid;
    for (double t = 0.1; t <= 0.9 && !mid; t += 0.02) {
        const auto p = s->wirePoint(w1.id, t);
        bool clear = p.has_value();
        for (const auto& pin : s->pins()) clear = clear && QLineF(pin.pos, *p).length() > 24 / scale;
        if (clear) mid = p;
    }
    ASSERT_TRUE(from && mid);
    const std::size_t undo = doc->undoCount();

    // Shift: no splice, nothing happens.
    sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, *mid, Qt::LeftButton, Qt::ShiftModifier);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, *mid, Qt::NoButton, Qt::ShiftModifier);
    ASSERT_EQ(doc->harness(), before);

    sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, *mid + QPointF(0, 3), Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, *mid + QPointF(0, 3), Qt::NoButton);
    const core::Harness& h = doc->harness();
    ASSERT_EQ(h.splices.size(), before.splices.size() + 1);
    ASSERT_EQ(h.wires.size(), before.wires.size() + 2);
    EXPECT_EQ(doc->undoCount(), undo + 1);  // one undo step
    const core::Splice& sp = h.splices.back();
    EXPECT_EQ(h.wires.back().from, from->endpoint);
    EXPECT_EQ(h.wires.back().to, core::Endpoint::atSplice(sp.id));
    EXPECT_EQ(core::findById(h.wires, w1.id)->name, "W1.1");
    doc->undo();
    EXPECT_EQ(doc->harness(), before);

    // Deleting a splice between two wires joins them again.
    auto split = core::ops::spliceWire(*doc, w1.id);
    ASSERT_TRUE(split);
    w.selection().set({split->splice}, nullptr);
    w.deleteSelection();
    EXPECT_EQ(doc->harness(), before);
}

TEST(NET_06, FullCavityOffersASplice) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    s->setWireTool(true);  // pins draw wires only with the wire tool
    auto* doc = w.session().current();
    const core::Harness before = doc->harness();
    const core::Wire w1 = before.wires[0];  // P1.1 -> P2.1
    const core::Id p2 = before.connectors[1].id;
    const auto from = cavityPin(*s, p2, freeCavity(*s, p2), true);
    const auto to = cavityPin(*s, w1.from.target, w1.from.cavity, true);  // P1.1, taken by W1
    ASSERT_TRUE(from && to && to->wired);

    int answer = 2;  // Cancel
    QList<QPair<QString, bool>> offered;
    s->setChooser([&](const QString&, const QList<QPair<QString, bool>>& options) {
        offered = options;
        return answer;
    });
    auto drag = [&] {
        sceneMouse(s, QEvent::GraphicsSceneMousePress, from->pos, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseMove, to->pos, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, to->pos, Qt::NoButton);
    };
    drag();
    ASSERT_EQ(offered.size(), 3);
    EXPECT_FALSE(offered[1].second);  // double crimp: the contact takes one wire
    EXPECT_EQ(doc->harness(), before);

    answer = 0;  // splice on W1 next to P1.1
    const std::size_t undo = doc->undoCount();
    drag();
    const core::Harness& h = doc->harness();
    ASSERT_EQ(h.splices.size(), before.splices.size() + 1);
    EXPECT_EQ(doc->undoCount(), undo + 1);
    const core::Id sp = h.splices.back().id;
    EXPECT_EQ(h.wires.back().to, core::Endpoint::atSplice(sp));
    int atCavity = 0;
    for (const core::Wire& x : h.wires) atCavity += (x.from == w1.from) + (x.to == w1.from);
    EXPECT_EQ(atCavity, 1);  // still one wire in P1.1
}

TEST(NET_07, ShieldTerminationAtBothCableEnds) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Cable c1 = doc->harness().cables[0];  // shielded pair: pigtail to P1.5 at end a, floating at end b
    ASSERT_TRUE(c1.shield.present);
    const std::size_t wires = doc->harness().wires.size();
    const auto markA = s->shieldMarkPos(c1.id, 0), markB = s->shieldMarkPos(c1.id, 1);
    ASSERT_TRUE(markA && markB);
    EXPECT_GT(QLineF(*markA, *markB).length(), 50);

    int answer = -1;
    QString title;
    QList<QPair<QString, bool>> offered;
    s->setChooser([&](const QString& t, const QList<QPair<QString, bool>>& options) {
        title = t;
        offered = options;
        return answer;
    });
    auto click = [&](QPointF p) {
        sceneMouse(s, QEvent::GraphicsSceneMousePress, p, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, p, Qt::NoButton);
    };
    auto cable = [&] { return *core::findById(doc->harness().cables, c1.id); };

    // A click on the mark of end b offers the four terminations, the current one marked; a solder sleeve.
    answer = 2;
    click(*markB);
    ASSERT_EQ(offered.size(), 4);
    EXPECT_TRUE(offered[0].first.startsWith(QString::fromUtf8("●")));  // floating now
    EXPECT_EQ(cable().shield.b.termination, core::ShieldTermination::SolderSleeve);
    EXPECT_EQ(cable().shield.a, c1.shield.a);
    settle();

    // Drain wire chosen from the menu: the next click on a pin terminates it there.
    const core::Id p2 = doc->harness().connectors[1].id;
    const auto pin = cavityPin(*s, p2, freeCavity(*s, p2), true);
    ASSERT_TRUE(pin);
    answer = 1;
    click(*s->shieldMarkPos(c1.id, 1));
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::Clicking);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, pin->pos, Qt::NoButton);
    click(pin->pos);
    EXPECT_EQ(cable().shield.b.termination, core::ShieldTermination::Pigtail);
    EXPECT_EQ(cable().shield.b.to, pin->endpoint);
    settle();

    // A drag from the mark of end a to another pin moves its drain there, as one undo step.
    const core::Id p1 = doc->harness().connectors[0].id;
    const auto other = cavityPin(*s, p1, freeCavity(*s, p1), true);
    ASSERT_TRUE(other);
    const std::size_t undo = doc->undoCount();
    const QPointF a = *s->shieldMarkPos(c1.id, 0);
    sceneMouse(s, QEvent::GraphicsSceneMousePress, a, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, other->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, other->pos, Qt::NoButton);
    EXPECT_EQ(cable().shield.a.to, other->endpoint);
    EXPECT_EQ(doc->undoCount(), undo + 1);
    EXPECT_EQ(doc->harness().wires.size(), wires);  // a drain is not a wire
}

TEST(LIB_12, NewConnectorFromAGenericTemplateWithItsInternalPartNumber) {
    DemoCopy demo;
    app::Session session;
    ASSERT_TRUE(session.open(fs::path(demo.project().toStdWString())));
    auto generic = session.library().find("GEN-CONN-2X8-2.54-P");
    ASSERT_TRUE(generic);
    app::PartEditorDialog dlg(session, *generic, false);
    auto* ipn = dlg.findChild<QLineEdit*>("internalPn");
    auto* mpn = dlg.findChild<QLineEdit*>("mpn");
    auto* destination = dlg.findChild<QComboBox*>("destination");
    ASSERT_TRUE(ipn && mpn && destination);
    // From a generic template: no placeholder part number, no "TO DEFINE", not generic any more.
    EXPECT_TRUE(mpn->text().isEmpty());
    EXPECT_FALSE(dlg.currentPart().attributes.boolean("generic", false));
    EXPECT_EQ(dlg.currentPart().description.find("TO DEFINE"), std::string::npos);
    ASSERT_EQ(dlg.currentPart().connector->cavities.size(), 16u);
    EXPECT_FALSE(dlg.save());  // the internal part number is required
    EXPECT_FALSE(dlg.status().isEmpty());
    // Characterised: 2 x 10 at 2.00 mm, names A1.., an internal and a manufacturer part number; saved in the project.
    dlg.fillGrid(2, 10, 2.0, true);
    ipn->setText("LVD-C-0001");
    mpn->setText("XYZ-20P");
    dlg.findChild<QLineEdit*>("manufacturer")->setText("Acme");
    dlg.findChild<QLineEdit*>("description")->setText("Board-to-wire connector 20 ways");
    ASSERT_EQ(destination->count(), 1);  // no company library here: the project's own
    if (const char* shot = std::getenv("LVDH_PART_EDITOR_SHOT")) {
        dlg.show();
        settle();
        dlg.grab().save(QString::fromLocal8Bit(shot));
    }
    ASSERT_TRUE(dlg.save()) << dlg.status().toStdString();
    EXPECT_EQ(dlg.savedKey(), "LVD-C-0001");
    ASSERT_EQ(session.project()->libraries, std::vector<std::string>{"libraries"});  // the project's own folder
    const fs::path dir = demo.dir() / "libraries";
    EXPECT_TRUE(fs::exists(dir / "LVD-C-0001.json"));

    // A library part like any other: found by the internal or the manufacturer part number.
    for (const char* pn : {"LVD-C-0001", "XYZ-20P"}) {
        auto p = session.library().find(pn);
        ASSERT_TRUE(p) << pn;
        EXPECT_EQ(p->key(), "LVD-C-0001");
        EXPECT_EQ(p->layer, lib::Layer::Project);
        ASSERT_TRUE(p->connector);
        EXPECT_TRUE(p->connector->cavity("B10"));
        EXPECT_NEAR(p->connector->face.width, 24.0, 1e-9);  // fitted to the new grid
        EXPECT_TRUE(p->connector->body.empty());  // the template's body was for the old grid: a box from the face
    }
    app::LibraryPanel panel(session);
    panel.setSearchText("XYZ-20P");
    EXPECT_EQ(panel.chosenPartNumber(), "LVD-C-0001");

    // The same internal part number again is refused.
    app::PartEditorDialog again(session, *generic, false);
    again.findChild<QLineEdit*>("internalPn")->setText("LVD-C-0001");
    EXPECT_FALSE(again.save());

    // Edited where it is: another manufacturer part number, same file, same key.
    app::PartEditorDialog edit(session, *session.library().find("LVD-C-0001"), true);
    auto* other = edit.findChild<QTableWidget*>("otherMpns");
    ASSERT_TRUE(other);
    other->insertRow(0);
    other->setItem(0, 0, new QTableWidgetItem("Other Co"));
    other->setItem(0, 1, new QTableWidgetItem("OC-20"));
    ASSERT_TRUE(edit.save()) << edit.status().toStdString();
    EXPECT_EQ(session.library().find("OC-20")->key(), "LVD-C-0001");
    int partFiles = 0;
    for (const auto& e : fs::directory_iterator(dir)) partFiles += e.path().extension() == ".json";
    EXPECT_EQ(partFiles, 1);

    // Used in a harness: referred to by the internal part number; the BOM shows both numbers.
    core::HarnessDocument* doc = session.current();
    core::Connector c = doc->harness().connectors[0];
    c.part = {"", "LVD-C-0001"};
    ASSERT_TRUE(core::ops::updateConnector(*doc, c));
    const bom::Bom b = bom::derive(doc->harness(), session.library());
    const auto line = std::find_if(b.lines.begin(), b.lines.end(), [](const bom::Line& l) { return l.partNumber == "LVD-C-0001"; });
    ASSERT_NE(line, b.lines.end());
    EXPECT_EQ(line->internalPn, "LVD-C-0001");
    EXPECT_EQ(line->mpn, "XYZ-20P");
    EXPECT_EQ(line->manufacturer, "Acme");
    ASSERT_EQ(line->alternates.size(), 1u);
    EXPECT_EQ(line->alternates[0], "OC-20 (Other Co)");
}

TEST(LIB_12, ContactsWiresAndCablesWithTheirProperties) {
    DemoCopy demo;
    app::Session session;
    ASSERT_TRUE(session.open(fs::path(demo.project().toStdWString())));
    auto field = [](QDialog& d, const char* name) {
        auto* e = d.findChild<QLineEdit*>(name);
        EXPECT_TRUE(e) << name;
        return e;
    };

    // Contact from scratch: wire range, strip length, tools, wires per contact.
    app::PartEditorDialog contact(session, app::PartEditorDialog::blank(lib::PartKind::Contact), false);
    EXPECT_FALSE(contact.findChild<QGroupBox*>("properties")->isHidden());
    field(contact, "internalPn")->setText("LVD-K-0001");
    field(contact, "attr_size")->setText("20");
    auto* gender = contact.findChild<QComboBox*>("attr_gender");
    ASSERT_TRUE(gender);
    gender->setCurrentIndex(gender->findData("socket"));
    field(contact, "attr_awg")->setText("24");
    field(contact, "attr_awg_max")->setText("20");
    field(contact, "attr_strip_mm")->setText("abc");
    EXPECT_FALSE(contact.save());
    EXPECT_TRUE(contact.status().contains("Strip length")) << contact.status().toStdString();
    field(contact, "attr_strip_mm")->setText("3.2");
    field(contact, "attr_crimp_tool")->setText("M22520/2-01");
    field(contact, "attr_max_wires")->setText("2");
    // A kind changed back and forth keeps what was typed.
    auto* kind = contact.findChild<QComboBox*>("kind");
    kind->setCurrentIndex(kind->findData(static_cast<int>(lib::PartKind::Wire)));
    EXPECT_TRUE(contact.findChild<QLineEdit*>("attr_od_mm"));
    kind->setCurrentIndex(kind->findData(static_cast<int>(lib::PartKind::Contact)));
    EXPECT_EQ(field(contact, "attr_size")->text(), "20");
    ASSERT_TRUE(contact.save()) << contact.status().toStdString();
    auto k = session.library().find("LVD-K-0001");
    ASSERT_TRUE(k);
    EXPECT_EQ(k->kind, lib::PartKind::Contact);
    EXPECT_EQ(k->attributes.str("gender"), "socket");
    EXPECT_DOUBLE_EQ(k->attributes.num("strip_mm", 0), 3.2);
    EXPECT_EQ(k->attributes.num("max_wires", 0), 2);
    const core::Json* awg = k->attributes.find("awg");
    ASSERT_TRUE(awg && awg->isArray() && awg->items().size() == 2);
    EXPECT_EQ(awg->items()[0].num(), 20);
    EXPECT_EQ(awg->items()[1].num(), 24);

    // Wire from a catalogue part: its gauge and colour are there; changed to 1/0 with an outer diameter.
    app::PartEditorDialog wire(session, *session.library().find("M22759/32-22-2"), false);
    EXPECT_EQ(field(wire, "attr_awg")->text(), "22");
    EXPECT_EQ(field(wire, "attr_color")->text(), "RD");
    EXPECT_EQ(field(wire, "mpn")->text(), "M22759/32-22-2");  // a real manufacturer part number is kept
    field(wire, "internalPn")->setText("LVD-W-1/0");
    field(wire, "attr_awg")->setText("1/0");
    field(wire, "attr_od_mm")->setText("9.1");
    ASSERT_TRUE(wire.save()) << wire.status().toStdString();
    auto w = session.library().find("LVD-W-1/0");
    ASSERT_TRUE(w);
    EXPECT_EQ(w->attributes.num("awg", 99), 0.0);
    EXPECT_EQ(w->attributes.str("insulation"), "XL-ETFE");  // other attributes of the template are kept
    core::Harness h = session.current()->harness();
    h.wires[0].part = {"", "LVD-W-1/0"};
    bool est = false;  // set when the diameter is an estimate
    EXPECT_DOUBLE_EQ(layout::wireOd(h, h.wires[0], &session.library(), est), 9.1);
    EXPECT_FALSE(est);

    // Cable from scratch: conductors, core colours, shield.
    app::PartEditorDialog cable(session, app::PartEditorDialog::blank(lib::PartKind::Cable), false);
    field(cable, "internalPn")->setText("LVD-CB-3");
    field(cable, "attr_conductors")->setText("3");
    field(cable, "attr_awg")->setText("22");
    field(cable, "attr_core_colors")->setText("BK, RD, WH");
    cable.findChild<QCheckBox*>("attr_shield")->setChecked(true);
    ASSERT_TRUE(cable.save()) << cable.status().toStdString();
    auto c = session.library().find("LVD-CB-3");
    ASSERT_TRUE(c);
    EXPECT_EQ(c->attributes.num("conductors", 0), 3);
    EXPECT_TRUE(c->attributes.boolean("shield", false));
    const core::Json* colours = c->attributes.find("core_colors");
    ASSERT_TRUE(colours && colours->isArray());
    ASSERT_EQ(colours->items().size(), 3u);
    EXPECT_EQ(colours->items()[2].str(), "WH");
}

TEST(LIB_12, ContactsFromTheLibraryGoIntoCavitiesAndPartsCanBeDeleted) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::Session& session = w.session();
    // Three contacts in the project library: socket size 20 (fits DE-9S), pin size 20, socket size 16.
    auto contact = [&](const char* ipn, const char* gender, const char* size) {
        lib::Part p = app::PartEditorDialog::blank(lib::PartKind::Contact);
        p.internalPn = ipn;
        p.attributes.set("gender", std::string(gender));
        p.attributes.set("size", std::string(size));
        ASSERT_TRUE(lib::savePart(demo.dir() / "libraries", p));
    };
    contact("LVD-K-S20", "socket", "20");
    contact("LVD-K-P20", "pin", "20");
    contact("LVD-K-S16", "socket", "16");
    session.reloadLibrary();
    auto* library = w.findChild<app::LibraryPanel*>();
    auto* properties = w.findChild<app::PropertiesPanel*>();
    ASSERT_TRUE(library && properties);
    core::HarnessDocument* doc = session.current();
    const core::Id p1 = doc->harness().connectors[0].id;  // DE-9S: wires in 1, 2, 3 and 6; 9 is empty
    auto contactOf = [&](const std::string& cavity) {
        for (const core::CavityUse& u : core::findById(doc->harness().connectors, p1)->cavities)
            if (u.cavity == cavity) return u.contact.mpn;
        return std::string{};
    };
    auto use = [&](const char* pn) { QMetaObject::invokeMethod(library, "partActivated", Q_ARG(QString, QString(pn))); };

    use("LVD-K-S20");  // no connector selected: nothing, a message
    EXPECT_EQ(contactOf("1"), "");
    w.selection().set({p1}, nullptr);
    settle();
    const std::size_t undo = doc->undoCount();
    use("LVD-K-S20");  // the wired cavities without a contact, one undo step
    EXPECT_EQ(doc->undoCount(), undo + 1);
    for (const char* c : {"1", "2", "3", "6"}) EXPECT_EQ(contactOf(c), "LVD-K-S20") << c;
    EXPECT_EQ(contactOf("4"), "");
    use("LVD-K-P20");  // the other gender: refused
    use("LVD-K-S16");  // no cavity of that size
    EXPECT_EQ(doc->undoCount(), undo + 1);
    // Selected cavities: only those.
    settle();
    QTableWidget* table = properties->cavityTable();
    for (int r = 0; r < table->rowCount(); ++r)
        if (table->item(r, 0)->text() == "4") table->selectRow(r);
    EXPECT_EQ(properties->assignContact(*session.library().find("LVD-K-S20")), 1);
    EXPECT_EQ(contactOf("4"), "LVD-K-S20");
    EXPECT_EQ(contactOf("5"), "");

    // Deleted: the confirmation says the project uses it; the file goes, the references stay in the harness.
    library->setSearchText("LVD-K-S20");
    ASSERT_EQ(library->chosenPartNumber(), "LVD-K-S20");
    QString asked;
    library->setConfirmer([&](const QString& text) {
        asked = text;
        return false;
    });
    EXPECT_FALSE(library->deleteChosen());  // declined: nothing happens
    EXPECT_TRUE(asked.contains("5")) << asked.toStdString();
    EXPECT_TRUE(session.library().find("LVD-K-S20"));
    library->setConfirmer([](const QString&) { return true; });
    EXPECT_TRUE(library->deleteChosen());
    EXPECT_FALSE(session.library().find("LVD-K-S20"));
    EXPECT_FALSE(fs::exists(demo.dir() / "libraries" / "LVD-K-S20.json"));
    EXPECT_EQ(contactOf("1"), "LVD-K-S20");
    // A built-in part cannot be deleted.
    library->setSearchText("DE-9S");
    EXPECT_FALSE(library->deleteChosen());
}

TEST(NET_22, MakeFlatCableOnTheSelectedConnectors) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    core::HarnessDocument* doc = w.session().current();
    std::vector<core::Id> stops;
    for (const char* refdes : {"J7", "J8"}) {
        core::Connector c;
        c.refdes = refdes;
        c.part = {"", "GEN-IDC-2X20-2.54-S"};
        stops.push_back(core::ops::addConnector(*doc, c));
    }
    // The connector suggests the cable of its pitch and positions.
    EXPECT_EQ(w.suggestedFlatCable(stops[0]), QStringLiteral("GEN-FC-1.27-40"));
    EXPECT_TRUE(w.suggestedFlatCable(doc->harness().connectors[0].id).isEmpty());  // a D-Sub: not an IDC connector
    const std::size_t undo = doc->undoCount();
    ASSERT_TRUE(w.makeFlatCable(stops, QStringLiteral("GEN-FC-1.27-40")));
    EXPECT_EQ(doc->undoCount(), undo + 1);
    const auto flat = std::find_if(doc->harness().cables.begin(), doc->harness().cables.end(),
                                   [](const core::Cable& c) { return c.kind == core::CableKind::Flat; });
    ASSERT_NE(flat, doc->harness().cables.end());
    EXPECT_EQ(flat->cores.size(), 40u);
    // Refused with a message: a cable for another connector size.
    EXPECT_FALSE(w.makeFlatCable(stops, QStringLiteral("GEN-FC-1.27-50")));
    EXPECT_FALSE(w.makeFlatCable(stops, QStringLiteral("NOT-A-PART")));
}

TEST(NET_16, AccessoriesAreAddedAndRemovedInTheConnectorProperties) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::Session& session = w.session();
    lib::Part shell = app::PartEditorDialog::blank(lib::PartKind::Backshell);
    shell.internalPn = "LVD-BS-09";
    shell.description = "Backshell, shell E";
    ASSERT_TRUE(lib::savePart(demo.dir() / "libraries", shell));
    session.reloadLibrary();
    auto* library = w.findChild<app::LibraryPanel*>();
    auto* properties = w.findChild<app::PropertiesPanel*>();
    core::HarnessDocument* doc = session.current();
    const core::Id p1 = doc->harness().connectors[0].id;
    auto accessories = [&] { return core::findById(doc->harness().connectors, p1)->accessories; };
    w.selection().set({p1}, nullptr);
    settle();
    // Use from the library, then a part number typed (kept even if not in the library).
    QMetaObject::invokeMethod(library, "partActivated", Q_ARG(QString, QString("LVD-BS-09")));
    ASSERT_EQ(accessories().size(), 1u);
    EXPECT_EQ(accessories()[0].mpn, "LVD-BS-09");
    EXPECT_TRUE(properties->addAccessory(QString("DUST-CAP-E")));
    settle();
    ASSERT_EQ(accessories().size(), 2u);
    ASSERT_EQ(properties->accessoryList()->count(), 2);
    EXPECT_TRUE(properties->accessoryList()->item(0)->text().contains("Backshell, shell E"));
    // A contact is not an accessory.
    EXPECT_FALSE(properties->addAccessory(*session.library().find("M39029/63-368")));
    // In the BOM, under accessories, one piece per connector.
    const bom::Bom b = bom::derive(doc->harness(), session.library());
    EXPECT_TRUE(std::any_of(b.lines.begin(), b.lines.end(),
                            [](const bom::Line& l) { return l.partNumber == "LVD-BS-09" && l.category == bom::Category::Accessory; }));
    // Removed, one undo step; undo brings it back.
    const std::size_t undo = doc->undoCount();
    EXPECT_TRUE(properties->removeAccessory(0));
    ASSERT_EQ(accessories().size(), 1u);
    EXPECT_EQ(accessories()[0].mpn, "DUST-CAP-E");
    EXPECT_EQ(doc->undoCount(), undo + 1);
    doc->undo();
    EXPECT_EQ(accessories().size(), 2u);
    EXPECT_FALSE(properties->removeAccessory(5));
    // NET-18, LIB-13: a generic hood brings its wire allowance, in the same undo step as the accessory.
    const double allowance = core::findById(doc->harness().connectors, p1)->allowance;
    const std::size_t before = doc->undoCount();
    EXPECT_TRUE(properties->addAccessory(QString("GEN-DHOOD-E-S-P-JS")));
    settle();
    ASSERT_EQ(accessories().size(), 3u);
    EXPECT_DOUBLE_EQ(core::findById(doc->harness().connectors, p1)->allowance, 32.0);
    EXPECT_EQ(doc->undoCount(), before + 1);
    doc->undo();
    EXPECT_EQ(accessories().size(), 2u);
    EXPECT_DOUBLE_EQ(core::findById(doc->harness().connectors, p1)->allowance, allowance);
}

TEST(PRJ_06, RevisionHistoryInThePropertiesAndOnTheSheets) {
    EXPECT_EQ(app::HarnessPropertiesDialog::nextRevision("A"), "B");
    EXPECT_EQ(app::HarnessPropertiesDialog::nextRevision("Z"), "AA");
    EXPECT_EQ(app::HarnessPropertiesDialog::nextRevision("AZ"), "BA");
    EXPECT_EQ(app::HarnessPropertiesDialog::nextRevision("09"), "10");
    EXPECT_EQ(app::HarnessPropertiesDialog::nextRevision(""), "A");
    EXPECT_EQ(app::HarnessPropertiesDialog::nextRevision("A.1"), "A.1-1");
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    core::HarnessDocument* doc = w.session().current();
    core::HarnessInfo start = doc->harness().info;
    start.history = {{"A", "2026-11-20", "LVD", "First issue"}};
    ASSERT_TRUE(core::ops::setInfo(*doc, start));
    app::HarnessPropertiesDialog dlg(doc->harness().info);
    dlg.findChild<QLineEdit*>("author")->setText("GR");
    dlg.newRevision();  // B, today, by GR, as a draft
    auto* history = dlg.findChild<QTableWidget*>("history");
    ASSERT_EQ(history->rowCount(), 2);
    history->item(1, 2)->setText("Shield drain moved to P1.5");
    history->insertRow(2);  // an empty row is dropped
    const core::HarnessInfo info = dlg.info();
    EXPECT_EQ(info.revision, "B");
    ASSERT_EQ(info.history.size(), 2u);
    EXPECT_EQ(info.history[1].revision, "B");
    EXPECT_EQ(info.history[1].author, "GR");
    EXPECT_EQ(info.history[1].description, "Shield drain moved to P1.5");
    EXPECT_EQ(info.history[1].date, QDate::currentDate().toString(Qt::ISODate).toStdString());
    EXPECT_EQ(info.status, core::HarnessStatus::Draft);
    // The sheets carry the revision block and the date of the current revision.
    core::HarnessInfo released = info;
    released.history[1].date = "2026-12-01";
    ASSERT_TRUE(core::ops::setInfo(*doc, released));
    settle();
    app::DrawingSet drawing(w.session(), *w.netlistScene());
    const fs::path dir = fs::temp_directory_path() / ("lvdh_rev_" + core::newUuid());
    fs::create_directories(dir);
    auto files = drawing.exportDxf(QString::fromStdWString((dir / "W1.dxf").wstring()), QPageSize(QPageSize::A3));
    ASSERT_TRUE(files) << files.error().message;
    QFile in(files->at(0));
    ASSERT_TRUE(in.open(QIODevice::ReadOnly));
    const QString sheet = QString::fromLatin1(in.readAll());
    in.close();
    for (const char* text : {"First issue", "Shield drain moved to P1.5", "2026-12-01", "Description"})
        EXPECT_TRUE(sheet.contains(text)) << text;
    fs::remove_all(dir);
}

TEST(R3D_02, RollOfTheSelectedConnectorInTheSidePanel) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    w.selectStage(app::Stage::Route3d);
    settle();
    app::Route3dPage* page = w.route3dPage();
    page->placeFromLayout();
    core::HarnessDocument* doc = w.session().current();
    auto* roll = page->findChild<QDoubleSpinBox*>("connectorRoll");
    auto* plus = page->findChild<QPushButton*>("rollPlus90");
    ASSERT_TRUE(roll && plus);
    w.selection().set({doc->harness().nodes[2].id}, nullptr);  // the branch point: no roll
    settle();
    EXPECT_FALSE(roll->isEnabled());
    w.selection().set({doc->harness().connectors[0].id}, nullptr);
    settle();
    ASSERT_TRUE(roll->isEnabled());
    plus->click();
    plus->click();
    EXPECT_EQ(doc->harness().nodes[0].roll3d, 180.0);
    settle();
    EXPECT_DOUBLE_EQ(roll->value(), 180.0);
    roll->setValue(45);
    EXPECT_EQ(doc->harness().nodes[0].roll3d, 45.0);
}

TEST(DRW_01, TitleBlockImportedFromDxf) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::DrawingsPage* page = w.drawingsPage();
    app::DrawingSet& drawing = page->drawing();
    EXPECT_FALSE(drawing.titleBlock());  // built-in
    const double builtIn = drawing.titleHeight();
    // A company-style title block drawn in CAD: 190 x 45 mm, with fields.
    draw::DxfWriter dw;
    dw.polyline("0", {{0, 0}, {190, 0}, {190, 45}, {0, 45}}, true);
    dw.line("0", {0, 15}, {190, 15});
    dw.text("0", {3, 30}, 5, "ACME HARNESS WORKS");
    dw.text("0", {3, 5}, 3.5, "P/N {pn}  REV {rev}  SHEET {sheet}/{sheets}  {unknown}");
    const fs::path src = demo.dir() / "acme_title.dxf";
    std::ofstream(src, std::ios::binary) << dw.finish();
    // A file that is not a DXF is refused and nothing is copied.
    const fs::path junk = demo.dir() / "junk.dxf";
    std::ofstream(junk, std::ios::binary) << "this is not a dxf";
    EXPECT_FALSE(page->importTitleBlock(QString::fromStdWString(junk.wstring()), false));
    EXPECT_TRUE(drawing.titleBlockFile().empty());
    ASSERT_TRUE(page->importTitleBlock(QString::fromStdWString(src.wstring()), false));
    EXPECT_TRUE(fs::exists(demo.dir() / "libraries" / "sheet_templates" / "title_block.dxf"));
    ASSERT_TRUE(drawing.titleBlock());
    EXPECT_NEAR(drawing.titleWidth(), 190, 0.01);
    EXPECT_NEAR(drawing.titleHeight(), 45, 1.0);
    EXPECT_GT(drawing.titleHeight(), builtIn);
    EXPECT_TRUE(page->findChild<QLabel*>("titleBlockInfo")->text().contains("title_block.dxf"));
    // The sheets carry it with the fields filled; an unknown field stays as written.
    const fs::path dxfDir = demo.dir() / "out";
    fs::create_directories(dxfDir);
    auto files = drawing.exportDxf(QString::fromStdWString((dxfDir / "W1.dxf").wstring()), QPageSize(QPageSize::A3));
    ASSERT_TRUE(files) << files.error().message;
    QFile in(files->at(0));
    ASSERT_TRUE(in.open(QIODevice::ReadOnly));
    const QString sheet = QString::fromLatin1(in.readAll());
    in.close();
    const std::string pn = w.session().current()->harness().info.partNumber;
    EXPECT_TRUE(sheet.contains("ACME HARNESS WORKS"));
    EXPECT_TRUE(sheet.contains(QString("P/N %1").arg(QString::fromStdString(pn)))) << pn;
    EXPECT_TRUE(sheet.contains(QString("SHEET 1/%1").arg(files->size())));
    EXPECT_TRUE(sheet.contains("{unknown}"));
    EXPECT_FALSE(sheet.contains("{pn}"));
    EXPECT_FALSE(sheet.contains("Part number"));  // the built-in title block is not drawn
    // Back to the built-in one.
    EXPECT_TRUE(page->removeProjectTitleBlock());
    EXPECT_FALSE(drawing.titleBlock());
    EXPECT_FALSE(page->removeProjectTitleBlock());
}

TEST(DRW_08, PrintingTheSetAndAnsiSheetSizes) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    // DRW-09: ANSI C to E offered next to ISO A4..A0.
    auto* sizes = w.drawingsPage()->findChild<QComboBox*>();
    ASSERT_TRUE(sizes);
    for (auto id : {QPageSize::AnsiC, QPageSize::AnsiD, QPageSize::AnsiE}) EXPECT_GE(sizes->findData(static_cast<int>(id)), 0);
    // DRW-08: the set on a printer (here the PDF printer, as the print dialog would set it up), every sheet.
    app::DrawingSet drawing(w.session(), *w.netlistScene());
    const fs::path out = fs::temp_directory_path() / ("lvdh_print_" + core::newUuid() + ".pdf");
    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(QString::fromStdWString(out.wstring()));
    auto r = drawing.print(printer, QPageSize(QPageSize::AnsiD));
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(*r, drawing.plan(QPageSize(QPageSize::AnsiD)).pages.size());
    EXPECT_GT(fs::file_size(out), 2000u);
    fs::remove(out);
}

// DRW-11: the sheets written without the window are those of the Drawings stage (DXF compared byte for byte; the
// PDF carries a creation date), a sheet list picks sheets, and SVG and PNG give one file per sheet.
TEST(DRW_11, ExportWithoutTheWindowMatchesTheDrawingsStage) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    const fs::path dir = fs::temp_directory_path() / ("lvdh_drw11_" + core::newUuid());
    fs::create_directories(dir);
    const QPageSize a3(QPageSize::A3);
    app::DrawingSet drawing(w.session(), *w.netlistScene());
    auto gui = drawing.exportDxf(QString::fromStdWString((dir / "gui.dxf").wstring()), a3);
    ASSERT_TRUE(gui) << gui.error().message;

    app::DrawingExportOptions o;
    o.input = fs::path(demo.project().toStdWString());
    o.out = dir / "cli.dxf";
    o.harness = "W1";
    auto cli = app::exportDrawings(o);
    ASSERT_TRUE(cli) << cli.error().message;
    ASSERT_EQ(cli->size(), gui->size());
    auto read = [](const QString& f) {
        std::ifstream in(fs::path(f.toStdWString()), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    for (qsizetype i = 0; i < cli->size(); ++i) EXPECT_EQ(read(cli->at(i)), read(gui->at(i))) << "sheet " << i + 1;

    o.out = dir / "two.svg";
    o.sheets = {2, 4};
    auto svg = app::exportDrawings(o);
    ASSERT_TRUE(svg) << svg.error().message;
    ASSERT_EQ(svg->size(), 2);
    EXPECT_TRUE(svg->at(1).endsWith("two-4.svg"));
    EXPECT_NE(read(svg->at(0)).find("<svg"), std::string::npos);

    auto img = drawing.renderSheet(1, QPageSize(QPageSize::A4), 50);
    ASSERT_TRUE(img) << img.error().message;
    EXPECT_NEAR(img->width(), 297 * 50 / 25.4, 1.0);
    EXPECT_FALSE(drawing.renderSheet(99, a3, 50));
    EXPECT_FALSE(drawing.renderSheet(1, a3, 5000));  // IO-07: bounded, no huge image
    fs::remove_all(dir);
}

TEST(PRJ_09, AutosaveKeepsUnsavedWorkAndRecoversIt) {
    DemoCopy demo;
    const fs::path harnessFile = demo.harnessFile();
    const std::string original = [&] {
        std::ifstream in(harnessFile, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }();
    std::string expected;
    {
        app::Session s;
        ASSERT_TRUE(s.open(fs::path(demo.project().toStdWString())));
        core::Wire w = s.current()->harness().wires[0];
        w.signal = "28V_AUTOSAVED";
        ASSERT_TRUE(core::ops::updateWire(*s.current(), w));
        auto n = s.autosave();
        ASSERT_TRUE(n) << n.error().message;
        EXPECT_EQ(*n, 1);
        EXPECT_TRUE(fs::exists(app::Session::autosavePath(harnessFile)));
        expected = core::writeHarness(s.current()->harness());
        // The program "stops" here: the session goes without saving or discarding.
    }
    std::ifstream in(harnessFile, std::ios::binary);
    EXPECT_EQ(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), original);  // user file untouched
    in.close();
    {
        app::Session s;
        ASSERT_TRUE(s.open(fs::path(demo.project().toStdWString())));
        const auto files = s.recoverableFiles();
        ASSERT_EQ(files.size(), 1u);
        EXPECT_EQ(files[0].filename(), harnessFile.filename());
        auto r = s.recoverAutosaves();
        ASSERT_TRUE(r) << r.error().message;
        EXPECT_EQ(*r, 1);
        EXPECT_TRUE(s.modified());  // recovered, not saved yet
        EXPECT_EQ(core::writeHarness(s.current()->harness()), expected);
        ASSERT_TRUE(s.save());
        EXPECT_FALSE(fs::exists(app::Session::autosavePath(harnessFile)));  // saved: nothing left to recover
        // Back to the saved state by undo: the next autosave removes a stale file.
        core::Wire w = s.current()->harness().wires[0];
        w.signal = "X";
        ASSERT_TRUE(core::ops::updateWire(*s.current(), w));
        ASSERT_TRUE(s.autosave());
        EXPECT_TRUE(fs::exists(app::Session::autosavePath(harnessFile)));
        s.current()->undo();
        ASSERT_TRUE(s.autosave());
        EXPECT_FALSE(fs::exists(app::Session::autosavePath(harnessFile)));
    }
    // A broken autosave is reported and left alone.
    {
        std::ofstream(app::Session::autosavePath(harnessFile), std::ios::binary) << "{ not json";
        app::Session s;
        ASSERT_TRUE(s.open(fs::path(demo.project().toStdWString())));
        ASSERT_EQ(s.recoverableFiles().size(), 1u);
        EXPECT_FALSE(s.recoverAutosaves());
        EXPECT_FALSE(s.modified());
        s.discardAutosaves();
        EXPECT_TRUE(s.recoverableFiles().empty());
    }
}

TEST(UI_03, CommandPaletteFindsAndRunsCommands) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    const QList<QAction*> all = app::CommandPalette::commands(&w);
    EXPECT_GT(all.size(), 20);
    for (QAction* a : all) EXPECT_FALSE(a->menu()) << app::CommandPalette::label(a).toStdString();
    app::CommandPalette palette(&w);
    palette.setFilter("export wire");
    EXPECT_EQ(palette.visibleCount(), 1);  // "Export Wire List"
    palette.setFilter("zzz nothing");
    EXPECT_EQ(palette.visibleCount(), 0);
    EXPECT_FALSE(palette.runCurrent());
    // Words in any order; the command runs.
    palette.setFilter("references wires");
    ASSERT_EQ(palette.visibleCount(), 1);
    QAction* refs = nullptr;
    for (QAction* a : all)
        if (app::CommandPalette::label(a) == "Wires as References") refs = a;
    ASSERT_TRUE(refs);
    const bool before = refs->isChecked();
    EXPECT_TRUE(palette.runCurrent());
    EXPECT_NE(refs->isChecked(), before);
    refs->trigger();  // back as it was (it is a saved setting)
    EXPECT_EQ(refs->isChecked(), before);
}

TEST(UI_01, EachStageKeepsItsDockLayout) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    QSettings().remove("window/v2");
    auto* properties = w.findChild<QDockWidget*>("propertiesDock");
    auto* problems = w.findChild<QDockWidget*>("problemsDock");
    auto* library = w.findChild<QDockWidget*>("libraryDock");
    ASSERT_TRUE(properties && problems && library);
    w.selectStage(app::Stage::Layout);
    settle();
    // Properties is on the editing stages too; the library only beside the netlist.
    EXPECT_TRUE(properties->isVisible());
    EXPECT_FALSE(library->isVisible());
    // The status bar problem button opens the Problems panel on a stage other than the netlist.
    w.showProblems();
    settle();
    EXPECT_TRUE(problems->isVisible());
    w.selectStage(app::Stage::Netlist);  // leaving Layout stores its arrangement
    settle();
    EXPECT_FALSE(QSettings().value(QString("window/v2/stage%1").arg(static_cast<int>(app::Stage::Layout))).toByteArray().isEmpty());
    EXPECT_TRUE(library->isVisible());
    EXPECT_FALSE(problems->isVisible());  // the netlist has its Problems tab
    w.selectStage(app::Stage::Layout);   // the stored arrangement comes back
    settle();
    EXPECT_TRUE(problems->isVisible());
    w.selectStage(app::Stage::Bom);
    settle();
    EXPECT_FALSE(properties->isVisible());
}

TEST(UI_01, PanelsTheUserMovedComeBackAfterARestart) {
    DemoCopy demo;
    for (const char* key : {"window/v2", "window/state", "window/geometry", "window/assistant"}) QSettings().remove(key);
    {
        MainWindow w;
        w.resize(1500, 900);
        w.show();
        ASSERT_TRUE(w.openFile(demo.project(), false));
        settle();
        auto* properties = w.findChild<QDockWidget*>("propertiesDock");
        auto* assistant = w.findChild<QDockWidget*>("assistantDock");
        ASSERT_TRUE(properties && assistant);
        w.selectStage(app::Stage::Layout);
        settle();
        // The user moves Properties to the left and puts the assistant in a tab behind it.
        w.addDockWidget(Qt::LeftDockWidgetArea, properties);
        w.showAssistant();
        w.tabifyDockWidget(properties, assistant);
        settle();
        properties->raise();
        settle();
        EXPECT_FALSE(assistant->isHidden());
        // A tab behind another panel is still open: it stays on the other stages and comes back on this one.
        w.selectStage(app::Stage::Netlist);
        settle();
        EXPECT_FALSE(assistant->isHidden());
        w.selectStage(app::Stage::Layout);
        settle();
        EXPECT_EQ(w.dockWidgetArea(properties), Qt::LeftDockWidgetArea);
        EXPECT_TRUE(w.tabifiedDockWidgets(properties).contains(assistant));
        // Leaving the stage through Help > Welcome Page keeps the arrangement too.
        w.addDockWidget(Qt::BottomDockWidgetArea, properties);
        settle();
        QAction* welcome = nullptr;
        for (QAction* a : w.findChildren<QAction*>())
            if (a->text() == MainWindow::tr("&Welcome Page")) welcome = a;
        ASSERT_TRUE(welcome);
        welcome->trigger();
        settle();
        w.selectStage(app::Stage::Layout);
        settle();
        EXPECT_EQ(w.dockWidgetArea(properties), Qt::BottomDockWidgetArea);
        if (w.session().modified()) ASSERT_TRUE(w.save());  // no "Unsaved changes" question on close (a copy of the demo)
        EXPECT_TRUE(w.close());
    }
    // A new session: the same arrangement and the assistant still open.
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* properties = w.findChild<QDockWidget*>("propertiesDock");
    auto* assistant = w.findChild<QDockWidget*>("assistantDock");
    ASSERT_TRUE(properties && assistant);
    w.selectStage(app::Stage::Layout);
    settle();
    EXPECT_EQ(w.dockWidgetArea(properties), Qt::BottomDockWidgetArea);
    EXPECT_FALSE(assistant->isHidden());
    w.selectStage(app::Stage::Netlist);
    settle();
    EXPECT_FALSE(assistant->isHidden());
    for (const char* key : {"window/v2", "window/state", "window/geometry", "window/assistant"}) QSettings().remove(key);
}

TEST(UI_01, PropertiesDescribeNodesAndSegments) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    core::HarnessDocument* doc = w.session().current();
    ASSERT_TRUE(doc);
    const core::Harness& h = doc->harness();
    ASSERT_FALSE(h.segments.empty());
    auto* panel = w.findChild<app::PropertiesPanel*>();
    ASSERT_TRUE(panel);
    auto shownText = [&] {
        QString all;
        for (QLabel* l : panel->findChildren<QLabel*>())
            if (l->isVisibleTo(panel)) all += l->text() + "\n";
        return all;
    };
    w.selection().set({h.segments.front().id}, nullptr);
    settle();
    EXPECT_TRUE(shownText().contains("Segment")) << shownText().toStdString();
    EXPECT_TRUE(shownText().contains("Length")) << shownText().toStdString();
    // A connector node shows its connector (reference and part fields).
    const auto node = std::find_if(h.nodes.begin(), h.nodes.end(), [](const core::Node& n) { return n.kind == core::NodeKind::Connector; });
    ASSERT_NE(node, h.nodes.end());
    w.selection().set({node->id}, nullptr);
    settle();
    const core::Connector* c = core::findById(h.connectors, node->ref);
    ASSERT_TRUE(c);
    bool found = false;
    for (QLineEdit* e : panel->findChildren<QLineEdit*>())
        if (e->isVisibleTo(panel) && e->text() == QString::fromStdString(c->refdes)) found = true;
    EXPECT_TRUE(found);
}

TEST(PRJ_10, LengthsInInchesAndSizesInSquareMillimetres) {
    EXPECT_NEAR(app::awgToMm2(22), 0.3255, 0.001);
    EXPECT_EQ(app::mm2ToAwg(0.5), 20);
    EXPECT_EQ(app::mm2ToAwg(1.5), 15);
    EXPECT_EQ(app::mm2ToAwg(50), 0);  // 1/0
    app::DisplayUnits mmUnits, inUnits{true, true};
    EXPECT_NEAR(*mmUnits.parseLength("1 in"), 25.4, 1e-12);
    EXPECT_NEAR(*inUnits.parseLength("100 mm"), 100, 1e-12);
    EXPECT_NEAR(*inUnits.parseLength("2"), 50.8, 1e-12);
    EXPECT_FALSE(inUnits.parseLength("-1"));
    EXPECT_EQ(*inUnits.parseGauge("22 AWG"), 22);
    EXPECT_EQ(*inUnits.parseGauge("1/0"), 0);
    EXPECT_EQ(*inUnits.parseGauge("0.5"), 20);
    EXPECT_EQ(*mmUnits.parseGauge("0.5 mm2"), 20);

    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::WireTableModel* m = w.wireModel();
    core::HarnessDocument* doc = w.session().current();
    core::ProjectSettings s;
    s.lengthUnit = "in";
    s.gaugeDisplay = "mm2";
    ASSERT_TRUE(w.session().setProjectSettings(s));
    settle();
    EXPECT_EQ(m->headerData(app::WireTableModel::Length, Qt::Horizontal, Qt::DisplayRole).toString(), "Length (in)");
    EXPECT_EQ(m->headerData(app::WireTableModel::Awg, Qt::Horizontal, Qt::DisplayRole).toString(), QString::fromUtf8("Size (mm²)"));
    // W1: 450 mm, 22 AWG.
    EXPECT_EQ(m->data(m->index(0, app::WireTableModel::Length), Qt::DisplayRole).toString(), QLocale().toString(450 / 25.4, 'f', 2));
    EXPECT_EQ(m->data(m->index(0, app::WireTableModel::Awg), Qt::DisplayRole).toString(), QLocale().toString(app::awgToMm2(22), 'f', 2));
    ASSERT_TRUE(m->setData(m->index(0, app::WireTableModel::Length), "10", Qt::EditRole));
    EXPECT_DOUBLE_EQ(doc->harness().wires[0].length, 254.0);  // the file keeps millimetres
    // W1 has a part: the picker gives AWG; a cross-section typed picks the nearest gauge of the family.
    ASSERT_TRUE(m->setData(m->index(0, app::WireTableModel::Awg), "20", Qt::EditRole));
    EXPECT_EQ(doc->harness().wires[0].part.mpn, "M22759/32-20-2");
    ASSERT_TRUE(m->setData(m->index(0, app::WireTableModel::Awg), "0.2 mm2", Qt::EditRole));
    EXPECT_EQ(doc->harness().wires[0].part.mpn, "M22759/32-24-2");
    // Layout tables follow.
    w.selectStage(app::Stage::Layout);
    settle();
    auto* segments = w.layoutPage()->findChild<QTableWidget*>();
    ASSERT_TRUE(segments);
    bool header = false;
    for (QTableWidget* t : w.layoutPage()->findChildren<QTableWidget*>())
        for (int c = 0; c < t->columnCount(); ++c)
            header = header || (t->horizontalHeaderItem(c) && t->horizontalHeaderItem(c)->text() == "Length (in)");
    EXPECT_TRUE(header);
    // The drawings follow: wire list and cut list columns, assembly dimensions and notes.
    app::DrawingSet drawing(w.session(), *w.netlistScene());
    const fs::path dxfDir = fs::temp_directory_path() / ("lvdh_units_" + core::newUuid());
    fs::create_directories(dxfDir);
    auto files = drawing.exportDxf(QString::fromStdWString((dxfDir / "W1.dxf").wstring()), QPageSize(QPageSize::A3));
    ASSERT_TRUE(files) << files.error().message;
    QString all;
    for (const QString& f : *files) {
        QFile in(f);
        if (in.open(QIODevice::ReadOnly)) all += QString::fromLatin1(in.readAll());
    }
    for (const char* text : {"Length (in)", "Cut length (in)", "Dimensions in inches", "11.81"}) EXPECT_TRUE(all.contains(text)) << text;
    fs::remove_all(dxfDir);
    // Saved with the project.
    ASSERT_TRUE(w.session().save());
    auto p = core::loadProjectFile(fs::path(demo.project().toStdWString()));
    ASSERT_TRUE(p);
    EXPECT_EQ(p->settings.lengthUnit, "in");
    EXPECT_EQ(p->settings.gaugeDisplay, "mm2");
}

TEST(FRM_04, PegsEditedOnTheFormboardStage) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    w.selectStage(app::Stage::Formboard);
    settle();
    app::FormboardScene* scene = w.formboardPage()->scene();
    core::HarnessDocument* doc = w.session().current();
    const std::size_t pegs = scene->board().pegs.size();
    const formboard::Board b = scene->board();
    const QPointF spot(b.min.x + 20, b.min.y + 20);
    ASSERT_TRUE(scene->addPegAt(spot));
    settle();
    EXPECT_EQ(scene->board().pegs.size(), pegs + 1);
    // A grip on every peg, the manual one among them.
    int grips = 0;
    for (QGraphicsItem* it : scene->items())
        if (it->flags() & QGraphicsItem::ItemIsMovable && it->zValue() == 6) ++grips;
    EXPECT_EQ(grips, static_cast<int>(pegs + 1));
    ASSERT_TRUE(scene->removePegAt(QPointF(b.pegs[0].at.x, b.pegs[0].at.y)));
    settle();
    EXPECT_EQ(scene->board().pegs.size(), pegs);
    EXPECT_EQ(doc->harness().board.removedPegs.size(), 1u);
    EXPECT_FALSE(scene->addPegAt(QPointF(-50, -50)));  // off the board
    // Board size changes keep the pegs changed by hand.
    auto* width = w.formboardPage()->findChild<QDoubleSpinBox*>();
    ASSERT_TRUE(width);
    width->setValue(width->value() + 100);
    QMetaObject::invokeMethod(width, "editingFinished");
    settle();
    EXPECT_EQ(doc->harness().board.extraPegs.size(), 1u);
    EXPECT_EQ(doc->harness().board.removedPegs.size(), 1u);
}

TEST(NET_07, DrainWireKeepsOffThePinsAndCanBeRoutedByHand) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Cable c1 = doc->harness().cables[0];  // pigtail to P1.5 at end a
    ASSERT_EQ(c1.shield.a.termination, core::ShieldTermination::Pigtail);
    const core::Id p1 = doc->harness().connectors[0].id;
    auto cable = [&] { return *core::findById(doc->harness().cables, c1.id); };
    // Automatic: no leg runs over the connector, and it enters the pin horizontally.
    auto offThePins = [&](const std::vector<QPointF>& pts) {
        const QRectF box = *s->blockRect(p1);
        for (std::size_t k = 0; k + 2 < pts.size(); ++k) {  // all but the last leg, which ends on the pin
            const QRectF leg = QRectF(pts[k], pts[k + 1]).normalized().adjusted(-0.5, -0.5, 0.5, 0.5);
            if (leg.intersects(box.adjusted(1, 1, -1, -1))) return false;
        }
        return std::abs(pts[pts.size() - 2].y() - pts.back().y()) < 0.5;
    };
    std::vector<QPointF> drain = s->drainPolyline(c1.id, 0);
    ASSERT_GE(drain.size(), 4u);
    EXPECT_EQ(drain.front(), *s->shieldMarkPos(c1.id, 0));
    EXPECT_TRUE(offThePins(drain));

    // A drag across its longest inner leg moves that leg, as manual bends saved in one undo step.
    std::size_t k = 0;
    for (std::size_t i = 1; i + 2 < drain.size(); ++i)
        if (k == 0 || QLineF(drain[i], drain[i + 1]).length() > QLineF(drain[k], drain[k + 1]).length()) k = i;
    ASSERT_GE(k, 1u);
    const bool vertical = std::abs(drain[k].x() - drain[k + 1].x()) < 0.5;
    const QPointF mid = (drain[k] + drain[k + 1]) / 2;
    const QPointF step = vertical ? QPointF(drain.back().x() >= s->blockRect(p1)->center().x() ? 40 : -40, 0) : QPointF(0, 40);
    const std::size_t undo = doc->undoCount();
    sceneMouse(s, QEvent::GraphicsSceneMousePress, mid, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, mid + step, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, mid + step, Qt::NoButton);
    EXPECT_EQ(doc->undoCount(), undo + 1);
    EXPECT_FALSE(cable().shield.a.diagramPath.empty());
    EXPECT_EQ(cable().shield.a.to, c1.shield.a.to);
    settle();
    const std::vector<QPointF> moved = s->drainPolyline(c1.id, 0);
    ASSERT_EQ(moved.size(), drain.size());
    EXPECT_NEAR(QLineF(moved[k], drain[k] + step).length(), 0.0, 0.5);
    EXPECT_NEAR(QLineF(moved[k + 1], drain[k + 1] + step).length(), 0.0, 0.5);
    EXPECT_EQ(moved.front(), drain.front());
    EXPECT_EQ(moved.back(), drain.back());
    EXPECT_TRUE(offThePins(moved));

    // A click on its shield mark offers the automatic route again, which forgets the bends.
    QList<QPair<QString, bool>> offered;
    s->setChooser([&](const QString&, const QList<QPair<QString, bool>>& options) {
        offered = options;
        return 4;
    });
    const QPointF mark = *s->shieldMarkPos(c1.id, 0);
    sceneMouse(s, QEvent::GraphicsSceneMousePress, mark, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, mark, Qt::NoButton);
    EXPECT_EQ(offered.size(), 5);
    EXPECT_TRUE(cable().shield.a.diagramPath.empty());
    EXPECT_EQ(cable().shield.a.termination, core::ShieldTermination::Pigtail);
}

TEST(NET_21, CompactCableAndDoubleClickToggle) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Cable c1 = doc->harness().cables[0];  // two cores P1 -> P2, shielded
    ASSERT_FALSE(c1.diagramCompact.has_value());
    auto cable = [&] { return *core::findById(doc->harness().cables, c1.id); };
    auto doubleClick = [&](QPointF p) {
        sceneMouse(s, QEvent::GraphicsSceneMousePress, p, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, p, Qt::NoButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseDoubleClick, p, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, p, Qt::NoButton);
        settle();
    };

    // By the threshold: two cores are not compact from 5, they are from 2.
    s->setCompactFrom(5);
    settle();
    EXPECT_FALSE(s->isCompact(c1.id));
    EXPECT_FALSE(s->jacketPoint(c1.id).has_value());
    s->setCompactFrom(2);
    settle();
    ASSERT_TRUE(s->isCompact(c1.id));
    const auto jacket = s->jacketPoint(c1.id);
    ASSERT_TRUE(jacket);
    EXPECT_TRUE(s->shieldMarkPos(c1.id, 0) && s->shieldMarkPos(c1.id, 1));  // symbols on the fan-out points
    // The cores are still pins-to-fan pieces that take a splice: the first point is the pin.
    const auto core = s->wirePoint(c1.cores[0], 0.0);
    ASSERT_TRUE(core);

    // A double-click on the jacket shows every core, saved with the cable; undo goes back to the threshold.
    const std::size_t undo = doc->undoCount();
    doubleClick(*jacket);
    EXPECT_EQ(cable().diagramCompact, std::optional<bool>(false));
    EXPECT_FALSE(s->isCompact(c1.id));
    EXPECT_EQ(doc->undoCount(), undo + 1);
    doc->undo();
    settle();
    EXPECT_FALSE(cable().diagramCompact.has_value());
    EXPECT_TRUE(s->isCompact(c1.id));

    // Never compact by threshold; a double-click on a core makes this cable compact anyway.
    s->setCompactFrom(0);
    settle();
    EXPECT_FALSE(s->isCompact(c1.id));
    const auto mid = s->wirePoint(c1.cores[0], 0.5);
    ASSERT_TRUE(mid);
    doubleClick(*mid);
    EXPECT_EQ(cable().diagramCompact, std::optional<bool>(true));
    EXPECT_TRUE(s->isCompact(c1.id));
}

TEST(NET_06, CompactOuterCableDrawsTheCablesInside) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    s->setCompactFrom(0);
    auto* doc = w.session().current();
    core::Cable outer;
    outer.name = "C2";
    outer.diagramCompact = true;
    const core::Id outerId = core::ops::addCable(*doc, outer, {});
    core::Cable pair = doc->harness().cables[0];
    pair.in = outerId;
    ASSERT_TRUE(core::ops::updateCable(*doc, pair));
    settle();
    // The outer cable is compact with the pair's cores; the pair has no jacket of its own.
    EXPECT_TRUE(s->isCompact(outerId));
    EXPECT_FALSE(s->isCompact(pair.id));
    EXPECT_FALSE(s->jacketPoint(pair.id).has_value());
    EXPECT_FALSE(s->shieldMarkPos(pair.id, 0).has_value());  // drawn by the outer cable
    // A double-click on one of the pair's cores expands the outer cable.
    const auto core = s->wirePoint(pair.cores[0], 0.1);  // on the fan-out piece, clear of the pin
    ASSERT_TRUE(core);
    sceneMouse(s, QEvent::GraphicsSceneMouseDoubleClick, *core, Qt::LeftButton);
    settle();
    EXPECT_EQ(core::findById(doc->harness().cables, outerId)->diagramCompact, std::optional<bool>(false));
    EXPECT_FALSE(s->isCompact(outerId));
    EXPECT_TRUE(s->shieldMarkPos(pair.id, 0).has_value());
}

TEST(NET_02, ShiftDragPicksPinsAndDragsThemAsAGroup) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    s->setWireTool(true);  // pins draw wires only with the wire tool
    auto* doc = w.session().current();
    const core::Harness before = doc->harness();
    const core::Id p1 = before.connectors[0].id, p2 = before.connectors[1].id;
    const auto a7 = cavityPin(*s, p1, "7", true), a8 = cavityPin(*s, p1, "8", true);
    const auto b10 = cavityPin(*s, p2, "10", false), b15 = cavityPin(*s, p2, "15", false);
    ASSERT_TRUE(a7 && a8 && b10 && b15);
    int answer = 3;  // twisted pair
    QString title;
    s->setChooser([&](const QString& t, const QList<QPair<QString, bool>>&) {
        title = t;
        return answer;
    });

    // Shift+drag from P1.7 to P1.8 picks both pins.
    sceneMouse(s, QEvent::GraphicsSceneMousePress, a7->pos, Qt::LeftButton, Qt::ShiftModifier);
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::SelectingPins);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, a8->pos, Qt::LeftButton, Qt::ShiftModifier);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, a8->pos, Qt::NoButton, Qt::ShiftModifier);
    EXPECT_EQ(s->pickedPinCount(), 2);

    // Not enough cavities after P2.15: nothing happens.
    auto drag = [&](QPointF from, QPointF to) {
        sceneMouse(s, QEvent::GraphicsSceneMousePress, from, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseMove, to, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, to, Qt::NoButton);
    };
    drag(a7->pos, b15->pos);
    EXPECT_EQ(doc->harness(), before);
    EXPECT_EQ(s->pickedPinCount(), 0);

    // Pick again and drag the group to P2.10: P1.7 -> P2.10, P1.8 -> P2.11, twisted, one undo step.
    sceneMouse(s, QEvent::GraphicsSceneMousePress, a7->pos, Qt::LeftButton, Qt::ShiftModifier);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, a8->pos, Qt::LeftButton, Qt::ShiftModifier);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, a8->pos, Qt::NoButton, Qt::ShiftModifier);
    const std::size_t undo = doc->undoCount();
    const auto b11 = cavityPin(*s, p2, "11", false);
    ASSERT_TRUE(b11);
    drag(a8->pos, b11->pos);  // the pressed pin is the second of the group: it goes to P2.11, P1.7 to P2.10
    const core::Harness& h = doc->harness();
    ASSERT_EQ(h.wires.size(), before.wires.size() + 2);
    EXPECT_EQ(doc->undoCount(), undo + 1);
    EXPECT_NE(title.indexOf("P2.10"), -1) << title.toStdString();
    const core::Wire& x = h.wires[h.wires.size() - 2];
    const core::Wire& y = h.wires.back();
    EXPECT_EQ(x.from, core::Endpoint::atCavity(p1, "7"));
    EXPECT_EQ(x.to, core::Endpoint::atCavity(p2, "10"));
    EXPECT_EQ(y.to, core::Endpoint::atCavity(p2, "11"));
    ASSERT_EQ(h.cables.size(), before.cables.size() + 1);
    EXPECT_EQ(h.cables.back().kind, core::CableKind::TwistedPair);
    EXPECT_EQ(h.cables.back().cores, (std::vector<core::Id>{x.id, y.id}));
}

TEST(NET_09, TwistBadgeOnSuggestedPairs) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Id p1 = doc->harness().connectors[0].id, p2 = doc->harness().connectors[1].id;
    core::Wire hi, lo;
    hi.from = core::Endpoint::atCavity(p1, "7");
    hi.to = core::Endpoint::atCavity(p2, "10");
    hi.signal = "CAN_H";
    lo.from = core::Endpoint::atCavity(p1, "8");
    lo.to = core::Endpoint::atCavity(p2, "11");
    lo.signal = "CAN_L";
    const core::Id h1 = core::ops::addWire(*doc, hi);
    const core::Id l1 = core::ops::addWire(*doc, lo);
    settle();
    const auto badge = s->pairBadgePos(h1);
    ASSERT_TRUE(badge);
    int answer = 0;
    s->setChooser([&](const QString&, const QList<QPair<QString, bool>>&) { return answer; });
    auto click = [&](QPointF p) {
        sceneMouse(s, QEvent::GraphicsSceneMousePress, p, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, p, Qt::NoButton);
        settle();
    };
    // Twist as a pair.
    click(*badge);
    ASSERT_FALSE(doc->harness().cables.empty());
    EXPECT_EQ(doc->harness().cables.back().cores, (std::vector<core::Id>{h1, l1}));
    EXPECT_FALSE(s->pairBadgePos(h1).has_value());
    doc->undo();
    settle();
    // Not a pair: a waiver of NET-09 on the CAN_H wire, and no more badge.
    answer = 2;
    click(*s->pairBadgePos(h1));
    ASSERT_FALSE(doc->harness().waivers.empty());
    EXPECT_EQ(doc->harness().waivers.back().object, h1);
    EXPECT_EQ(doc->harness().waivers.back().check, "NET-09");
    EXPECT_FALSE(s->pairBadgePos(h1).has_value());
}

TEST(NET_01, DraggingASegmentSavesTheBends) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Wire w3 = doc->harness().wires[2];  // SP1 -> P2.9: a Z with one inner segment
    const auto before = s->wirePolyline(w3.id);
    ASSERT_EQ(before.size(), 4u);
    ASSERT_NEAR(before[1].x(), before[2].x(), 0.5);  // the inner segment is vertical
    const QPointF mid = (before[1] + before[2]) / 2;
    const std::size_t undo = doc->undoCount();
    sceneMouse(s, QEvent::GraphicsSceneMousePress, mid, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, mid + QPointF(23, 5), Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, mid + QPointF(42, 9), Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, mid + QPointF(42, 9), Qt::NoButton);
    settle();
    const core::Wire* moved = core::findById(doc->harness().wires, w3.id);
    ASSERT_EQ(moved->diagramPath.size(), 2u);
    const double x = std::round((before[1].x() + 42) / 10) * 10;  // on the grid, only across
    EXPECT_DOUBLE_EQ(moved->diagramPath[0].x, x);
    EXPECT_DOUBLE_EQ(moved->diagramPath[1].x, x);
    EXPECT_DOUBLE_EQ(moved->diagramPath[0].y, before[1].y());
    EXPECT_EQ(doc->undoCount(), undo + 1);
    const auto after = s->wirePolyline(w3.id);
    ASSERT_EQ(after.size(), 4u);
    EXPECT_DOUBLE_EQ(after[1].x(), x);
    EXPECT_EQ(after.front(), before.front());  // still on its pins
    EXPECT_EQ(after.back(), before.back());

    // Moving the splice keeps the lane and joins the pin orthogonally.
    const core::Id sp1 = doc->harness().splices[0].id;
    const QPointF at = s->blockPosition(sp1).value_or(QPointF());
    core::ops::moveOnDiagram(*doc, {{sp1, {at.x(), at.y() + 40}}});
    settle();
    const auto shifted = s->wirePolyline(w3.id);
    ASSERT_GE(shifted.size(), 4u);
    for (std::size_t i = 1; i < shifted.size(); ++i)
        EXPECT_TRUE(std::abs(shifted[i].x() - shifted[i - 1].x()) < 0.5 || std::abs(shifted[i].y() - shifted[i - 1].y()) < 0.5);
    EXPECT_TRUE(std::any_of(shifted.begin(), shifted.end(), [&](const QPointF& p) { return std::abs(p.x() - x) < 0.5; }));
}

TEST(NET_01, TidyWiresUsesSeparateLanesClearOfBlocks) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Id p1 = doc->harness().connectors[0].id, p2 = doc->harness().connectors[1].id;
    std::vector<core::Id> added;
    for (const auto& [a, b] : std::vector<std::pair<std::string, std::string>>{{"4", "12"}, {"7", "13"}, {"8", "14"}}) {
        core::Wire x;
        x.from = core::Endpoint::atCavity(p1, a);
        x.to = core::Endpoint::atCavity(p2, b);
        added.push_back(core::ops::addWire(*doc, x));
    }
    settle();
    const std::size_t undo = doc->undoCount();
    EXPECT_GT(s->tidyWires(), 0);
    EXPECT_EQ(doc->undoCount(), undo + 1);
    settle();
    std::set<double> lanes;
    const QRectF splice = s->blockRect(doc->harness().splices[0].id).value_or(QRectF());
    for (const core::Wire& x : doc->harness().wires) {
        const auto pts = s->wirePolyline(x.id);
        if (pts.size() != 4 || x.cable.size()) continue;
        EXPECT_TRUE(lanes.insert(pts[1].x()).second) << x.name << " shares a lane";
        const double y0 = std::min(pts[1].y(), pts[2].y()), y1 = std::max(pts[1].y(), pts[2].y());
        const bool through = pts[1].x() >= splice.left() && pts[1].x() <= splice.right() && y1 >= splice.top() && y0 <= splice.bottom();
        if (x.from.target == p1 && x.to.target == p2) EXPECT_FALSE(through) << x.name << " crosses SP1";
    }
    EXPECT_GE(lanes.size(), 3u);
    // A second run changes nothing.
    EXPECT_EQ(s->tidyWires(), 0);
}

TEST(NET_01, DestinationReferences) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Harness before = doc->harness();
    const core::Id w1 = before.wires[0].id;
    s->setReferencesAll(true);
    settle();
    EXPECT_TRUE(s->isReference(w1));
    EXPECT_TRUE(s->wirePolyline(w1).empty());  // stubs, not a line
    const auto tag = s->referenceTagPos(w1, 1);
    ASSERT_TRUE(tag);
    sceneMouse(s, QEvent::GraphicsSceneMouseDoubleClick, *tag, Qt::LeftButton);
    EXPECT_EQ(w.selection().ids(), std::vector<core::Id>{w1});
    // One wire back as a line; the file never changes.
    s->setWireReference(w1, false);
    settle();
    EXPECT_FALSE(s->isReference(w1));
    EXPECT_TRUE(s->isReference(before.wires[1].id));
    s->setReferencesAll(false);
    s->setBlockReferences(before.connectors[1].id, true);  // the wires of P2
    settle();
    EXPECT_TRUE(s->isReference(w1));
    EXPECT_FALSE(s->isReference(before.wires[1].id));  // W2: P1 -> SP1
    EXPECT_EQ(doc->harness(), before);
    EXPECT_FALSE(doc->modified());
}

TEST(NET_02, MoveIsTheDefaultToolAndWiresNeedTheWireTool) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Id p1 = doc->harness().connectors[0].id, p2 = doc->harness().connectors[1].id;
    const auto from = cavityPin(*s, p1, freeCavity(*s, p1), true);
    const auto to = cavityPin(*s, p2, freeCavity(*s, p2), false);
    ASSERT_TRUE(from && to);
    EXPECT_FALSE(s->wireTool());
    const std::size_t wires = doc->harness().wires.size();
    const QPointF before = *s->blockPosition(p1);
    // A drag from a pin moves the block.
    const QPointF grip = from->pos - QPointF(30, 0);  // on the row, inside the block
    sceneMouse(s, QEvent::GraphicsSceneMousePress, grip, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, grip + QPointF(40, 60), Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, grip + QPointF(40, 60), Qt::NoButton);
    settle();
    EXPECT_EQ(doc->harness().wires.size(), wires);
    EXPECT_NE(*s->blockPosition(p1), before);
    EXPECT_EQ(s->wireMode(), app::NetlistScene::WireMode::None);
    // With the wire tool the same gesture on a pin draws a wire; Esc twice leaves the tool.
    s->setWireTool(true);
    const auto a = cavityPin(*s, p1, freeCavity(*s, p1), true);
    const auto b = cavityPin(*s, p2, freeCavity(*s, p2), false);
    sceneMouse(s, QEvent::GraphicsSceneMousePress, a->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, b->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, b->pos, Qt::NoButton);
    EXPECT_EQ(doc->harness().wires.size(), wires + 1);
    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(s, &esc);
    EXPECT_FALSE(s->wireTool());
}

TEST(NET_01, BadBendsAreDrawnOrthogonalAndRepairedWhenDragged) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    core::Wire w3 = doc->harness().wires[2];  // SP1 -> P2.9
    const auto autoPts = s->wirePolyline(w3.id);
    ASSERT_EQ(autoPts.size(), 4u);
    const double x = autoPts[1].x();
    // As saved by the old drag: a diagonal and a straight run of three points.
    w3.diagramPath = {{x, autoPts[1].y()}, {x, autoPts[1].y() + 10}, {x, autoPts[2].y() - 10}, {x - 10, autoPts[2].y() + 5}};
    ASSERT_TRUE(core::ops::updateWire(*doc, w3));
    settle();
    auto orthogonal = [](const std::vector<QPointF>& pts) {
        for (std::size_t i = 1; i < pts.size(); ++i)
            if (std::abs(pts[i].x() - pts[i - 1].x()) > 0.01 && std::abs(pts[i].y() - pts[i - 1].y()) > 0.01) return false;
        return true;
    };
    const auto drawn = s->wirePolyline(w3.id);
    ASSERT_GE(drawn.size(), 3u);
    EXPECT_TRUE(orthogonal(drawn));
    for (std::size_t i = 1; i + 1 < drawn.size(); ++i) {  // no point in the middle of a straight run
        const bool sameX = std::abs(drawn[i - 1].x() - drawn[i].x()) < 0.01 && std::abs(drawn[i].x() - drawn[i + 1].x()) < 0.01;
        const bool sameY = std::abs(drawn[i - 1].y() - drawn[i].y()) < 0.01 && std::abs(drawn[i].y() - drawn[i + 1].y()) < 0.01;
        EXPECT_FALSE(sameX || sameY) << i;
    }
    for (std::size_t i = 1; i + 2 < drawn.size(); ++i) {  // no narrow back-track over itself
        const QPointF a = drawn[i - 1], b = drawn[i], c = drawn[i + 1], d = drawn[i + 2];
        const bool vertical = std::abs(a.x() - b.x()) < 0.01 && std::abs(c.x() - d.x()) < 0.01;
        if (vertical && QLineF(b, c).length() <= 20) EXPECT_GT((b.y() - a.y()) * (d.y() - c.y()), 0) << i;
    }
    // Dragging every inner segment in turn keeps it orthogonal, and so do the saved bends.
    for (int round = 0; round < 3; ++round) {
        const auto pts = s->wirePolyline(w3.id);
        if (pts.size() < 4) break;
        const QPointF mid = pts[1] + (pts[2] - pts[1]) * 0.8;  // clear of the C1 cable symbol
        w.selection().set({w3.id}, nullptr);  // W2 shares this leg (both leave SP1): the selected wire moves
        settle();
        sceneMouse(s, QEvent::GraphicsSceneMousePress, mid, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseMove, mid + QPointF(20, 20), Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, mid + QPointF(20, 20), Qt::NoButton);
        settle();
        EXPECT_TRUE(orthogonal(s->wirePolyline(w3.id))) << round;
        const core::Wire* saved = core::findById(doc->harness().wires, w3.id);
        std::vector<QPointF> bends;
        for (const core::Point2& p : saved->diagramPath) bends.emplace_back(p.x, p.y);
        EXPECT_TRUE(orthogonal(bends)) << round;
    }
}

TEST(NET_04, PinNamesDialogAppliesNamesAndDirections) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* doc = w.session().current();
    const core::Connector p1 = doc->harness().connectors[0];  // DE-9S: cavities 1..9
    app::PinNamesDialog dlg(w.session(), p1.id, &w);
    ASSERT_EQ(dlg.table()->rowCount(), 9);
    exchange::PinImport im;
    im.pins = {{"4", "CAN_H", core::PinDirection::InOut}, {"7", "TEMP", core::PinDirection::In}};
    EXPECT_EQ(dlg.applyImport(im, true), 2);
    const auto pins = dlg.pins();
    ASSERT_EQ(pins.size(), 9u);
    EXPECT_EQ(pins[3].name, "CAN_H");
    EXPECT_EQ(pins[6].direction, core::PinDirection::In);
    const std::size_t undo = doc->undoCount();
    ASSERT_TRUE(w.applyPinNames(p1.id, pins));
    EXPECT_EQ(doc->undoCount(), undo + 1);
    const core::Connector* c = core::findById(doc->harness().connectors, p1.id);
    const auto use = std::find_if(c->cavities.begin(), c->cavities.end(), [](const core::CavityUse& u) { return u.cavity == "7"; });
    ASSERT_NE(use, c->cavities.end());
    EXPECT_EQ(use->name, "TEMP");
    EXPECT_EQ(use->direction, core::PinDirection::In);

    // The sheet dialog maps a chosen sheet and columns.
    table::NamedSheet notes{"Notes", {{"x"}}};
    table::NamedSheet pinsSheet{"J1", {{"Signal", "Contact", "I/O"}, {"PWR", "1", "in"}, {"RTN", "2", ""}}};
    app::PinSheetDialog map({notes, pinsSheet}, {"1", "2", "3"}, &w);
    map.setSheet(1);
    const auto r = map.result();  // columns guessed from the header: contact, signal, I/O
    ASSERT_EQ(r.pins.size(), 2u);
    EXPECT_EQ(r.pins[0].name, "PWR");
    EXPECT_EQ(r.pins[0].direction, core::PinDirection::In);
    EXPECT_TRUE(map.hasDirection());
}

TEST(NET_02, EmptyCavitiesHaveNoPin) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* doc = w.session().current();
    core::Connector c = doc->harness().connectors[0];
    const std::string spare = freeCavity(*w.netlistScene(), c.id);
    core::CavityUse use;
    use.cavity = spare;
    use.treatment = core::CavityTreatment::Plug;
    c.cavities.push_back(use);
    ASSERT_TRUE(core::ops::updateConnector(*doc, c));
    settle();
    EXPECT_FALSE(cavityPin(*w.netlistScene(), c.id, spare, true).has_value());
}

TEST(NET_05, ColourCodesAreNormalised) {
    EXPECT_EQ(app::normalizeColorCode("wh-bu"), "WH/BU");
    EXPECT_EQ(app::normalizeColorCode("WH BU"), "WH/BU");
    EXPECT_EQ(app::normalizeColorCode("whbu"), "WH/BU");
    EXPECT_EQ(app::normalizeColorCode("9/6"), "WH/BU");
    EXPECT_EQ(app::normalizeColorCode("96"), "WH/BU");  // MIL-STD-681 digits, as in M22759/16-20-96
    EXPECT_EQ(app::normalizeColorCode("2"), "RD");
    EXPECT_EQ(app::normalizeColorCode("blk"), "BK");
    EXPECT_EQ(app::normalizeColorCode("gnye"), "GNYE");
    EXPECT_EQ(app::normalizeColorCode("wh/bu/rd"), "WH/BU/RD");
    EXPECT_EQ(app::normalizeColorCode("natural"), "NATURAL");  // unknown codes are kept
    EXPECT_EQ(app::normalizeColorCode("  "), "");
}

TEST(NET_05, ColourPickerAndTableUseCanonicalCodes) {
    app::ColorPopup popup;
    QString picked;
    QObject::connect(&popup, &app::ColorPopup::chosen, [&picked](const QString& c) { picked = c; });
    popup.setCode("wh");
    EXPECT_EQ(popup.baseList()->currentItem()->data(Qt::UserRole).toString(), "WH");
    for (int i = 0; i < popup.stripeList()->count(); ++i)
        if (popup.stripeList()->item(i)->data(Qt::UserRole).toString() == "BU") emit popup.stripeList()->itemClicked(popup.stripeList()->item(i));
    EXPECT_EQ(picked, "WH/BU");

    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* m = w.wireModel();
    ASSERT_TRUE(m->setData(m->index(0, app::WireTableModel::Color), "9-6", Qt::EditRole));
    EXPECT_EQ(w.session().current()->harness().wires[0].color, "WH/BU");
}

TEST(NET_05, GaugeCellChangesThePartOrStoresTheGauge) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* m = w.wireModel();
    const auto& wires = [&]() -> const std::vector<core::Wire>& { return w.session().current()->harness().wires; };
    const QModelIndex awg0 = m->index(0, app::WireTableModel::Awg);
    EXPECT_TRUE(m->flags(awg0) & Qt::ItemIsEditable);
    EXPECT_EQ(m->data(awg0, app::WireTableModel::GaugeChoicesRole).toList().size(), 8);  // M22759/32: 26 .. 12
    // W1 is M22759/32-22-2 (red): 20 AWG gives the red 20 AWG part.
    ASSERT_TRUE(m->setData(awg0, "20", Qt::EditRole));
    EXPECT_EQ(wires()[0].part.mpn, "M22759/32-20-2");
    EXPECT_FALSE(wires()[0].gauge);
    EXPECT_FALSE(m->setData(awg0, "8", Qt::EditRole));  // not in the family

    // A wire without a part: the gauge is kept as such, and the part chosen later clears it when it agrees.
    ASSERT_TRUE(m->setData(m->index(1, app::WireTableModel::Part), "", Qt::EditRole));
    const QModelIndex awg1 = m->index(1, app::WireTableModel::Awg);
    EXPECT_GT(m->data(awg1, app::WireTableModel::GaugeChoicesRole).toList().size(), 10);
    ASSERT_TRUE(m->setData(awg1, "1/0", Qt::EditRole));
    EXPECT_EQ(wires()[1].gauge, 0.0);
    EXPECT_EQ(m->data(awg1, Qt::DisplayRole).toString(), "1/0");
    ASSERT_TRUE(m->setData(awg1, "18", Qt::EditRole));
    ASSERT_TRUE(m->setData(m->index(1, app::WireTableModel::Part), "M22759/32-18-0", Qt::EditRole));
    EXPECT_FALSE(wires()[1].gauge);

    // A cable core takes the cable's gauge.
    EXPECT_FALSE(m->flags(m->index(3, app::WireTableModel::Awg)) & Qt::ItemIsEditable);
}

TEST(UI_01, Screenshot) {
    const QString out = qEnvironmentVariable("LVDH_SCREENSHOT");
    if (out.isEmpty()) GTEST_SKIP() << "set LVDH_SCREENSHOT=<file.png> to write a screenshot";
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    // LVDH_COMPACT_FROM=2 draws the demo's pair compact (NET-21).
    if (const int n = qEnvironmentVariableIntValue("LVDH_COMPACT_FROM")) w.netlistScene()->setCompactFrom(n);
    settle();
    w.selection().set({w.session().current()->harness().connectors[0].id}, nullptr);
    w.problemsModel()->recheckNow();
    settle();
    EXPECT_TRUE(w.grab().save(out));
}

// Not a check: the screenshots of the user manual (docs/manual/images), written to $LVDH_MANUAL_SHOTS=<folder>.
// Run without QT_QPA_PLATFORM (a real GPU platform) so the 3D stage is drawn:
//   lvdharness_ui_tests --gtest_filter=MANUAL.Screenshots
TEST(MANUAL, Screenshots) {
    const QString dirText = qEnvironmentVariable("LVDH_MANUAL_SHOTS");
    if (dirText.isEmpty()) GTEST_SKIP() << "set LVDH_MANUAL_SHOTS=<folder> to write the manual screenshots";
    const fs::path dir(dirText.toStdWString());
    fs::create_directories(dir);
    auto save = [&](QWidget& widget, const char* name) {
        settle();
        EXPECT_TRUE(widget.grab().save(QString::fromStdWString((dir / name).wstring()))) << name;
    };
    DemoCopy demo;
    QSettings().remove("recent/files");  // the welcome page without the files of earlier test runs
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    save(w, "welcome.png");
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::Session& session = w.session();
    core::HarnessDocument& doc = *session.current();
    const core::Harness& h = doc.harness();

    // Netlist with P1 selected: canvas, tables, library, properties.
    w.selection().set({h.connectors[0].id}, nullptr);
    w.problemsModel()->recheckNow();
    save(w, "netlist.png");

    // AI assistant (AI-06): a recorded answer of an agent, played by CMake.
    {
        app::AssistantPanel* panel = w.assistant();
        const bool wasOn = panel->assistantOn();
        panel->setAssistantOn(true);
        const fs::path stream = demo.dir() / "assistant.jsonl";
        {
            std::ofstream f(stream, std::ios::binary);
            f << R"({"type":"system","subtype":"init","session_id":"m1"})" << "\n"
              << R"({"type":"assistant","message":{"content":[{"type":"tool_use","name":"mcp__lvdharness__get_harness","input":{}}]}})" << "\n"
              << R"({"type":"assistant","message":{"content":[{"type":"tool_use","name":"mcp__lvdharness__add_wires","input":{}}]}})" << "\n"
              << R"({"type":"assistant","message":{"content":[{"type":"text","text":"Added **W4** from P1.4 to P2.4, 22 AWG green. The checks report no new problem."}]}})" << "\n"
              << R"({"type":"result","subtype":"success","is_error":false,"session_id":"m1"})" << "\n";
        }
        panel->setAgents({{"fake", "Claude Code", LVD_CMAKE_COMMAND, app::AgentInfo::Format::Claude,
                           {"-E", "cat", QString::fromStdWString(stream.wstring())}}});
        bool done = false;
        auto c = QObject::connect(panel, &app::AssistantPanel::turnFinished, [&] { done = true; });
        w.showAssistant();
        ASSERT_TRUE(panel->send("Add a green 22 AWG wire from P1.4 to P2.4"));
        QElapsedTimer t;
        t.start();
        while (!done && t.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QObject::disconnect(c);
        save(w, "assistant.png");
        w.findChild<QDockWidget*>("assistantDock")->close();
        panel->newConversation();
        panel->setAssistantOn(wasOn);
    }

    // Library: configurator, part editor (connector from the generic one, contact).
    {
        app::ConfiguratorDialog dlg(session.library(), *session.library().generator("d38999"));
        dlg.show();
        save(dlg, "configurator.png");
    }
    {
        app::PartEditorDialog dlg(session, *session.library().find("GEN-CONN-2X8-2.54-P"), false);
        dlg.fillGrid(2, 10, 2.0, true);
        dlg.findChild<QLineEdit*>("internalPn")->setText("LVD-C-0001");
        dlg.findChild<QLineEdit*>("manufacturer")->setText("Acme");
        dlg.findChild<QLineEdit*>("mpn")->setText("XYZ-20P");
        dlg.findChild<QLineEdit*>("description")->setText("Board-to-wire connector 20 ways, pins");
        dlg.show();
        save(dlg, "part-editor-connector.png");
    }
    {
        app::PartEditorDialog dlg(session, app::PartEditorDialog::blank(lib::PartKind::Contact), false);
        dlg.findChild<QLineEdit*>("internalPn")->setText("LVD-K-0020");
        dlg.findChild<QLineEdit*>("description")->setText("Crimp socket contact, size 20");
        dlg.findChild<QLineEdit*>("attr_size")->setText("20");
        auto* gender = dlg.findChild<QComboBox*>("attr_gender");
        gender->setCurrentIndex(gender->findData("socket"));
        dlg.findChild<QLineEdit*>("attr_awg")->setText("24");
        dlg.findChild<QLineEdit*>("attr_awg_max")->setText("20");
        dlg.findChild<QLineEdit*>("attr_strip_mm")->setText("3.2");
        dlg.findChild<QLineEdit*>("attr_crimp_tool")->setText("M22520/2-01");
        dlg.findChild<QLineEdit*>("attr_positioner")->setText("M22520/2-08");
        dlg.resize(1000, 520);
        dlg.show();
        save(dlg, "part-editor-contact.png");
    }

    // Layout: SP1 gets its node on opening; joined to the branch point; a heat-shrink sleeve and a cable tie.
    w.selectStage(app::Stage::Layout);
    settle();
    const core::Id branch = h.nodes[2].id, sp1 = h.nodes.back().id;
    ASSERT_TRUE(layout::addSegment(doc, branch, sp1, 80));
    const core::Id b1 = h.segments[0].id;
    const lib::Part* sleeve = layout::suggestBundlePart(session.library(), layout::BundlePart::HeatShrink, 4.0);
    ASSERT_TRUE(sleeve);
    ASSERT_TRUE(layout::addCovering(doc, b1, lib::refOf(*sleeve), 20.0, 60.0));
    ASSERT_TRUE(layout::addTie(doc, b1, 150.0, {}));
    w.selection().set({b1}, nullptr);
    settle();
    w.layoutPage()->zoomToFit();
    save(w, "layout.png");

    // 3D route: placed from the layout, a bend on B1 with a clamp.
    w.selectStage(app::Stage::Route3d);
    settle();
    app::Route3dPage* page = w.route3dPage();
    page->placeFromLayout();
    settle();
    const auto& path = page->placement().path.at(b1);
    const core::Point3 mid{(path.front().x + path.back().x) / 2, (path.front().y + path.back().y) / 2, 120};
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b1, {mid}, &session.library()));
    w.selection().set({b1}, nullptr);
    settle();
    page->addRoutingAid(layout::BundlePart::Clamp);
    settle();
    for (auto v : {app::Route3dPage::Top, app::Route3dPage::Front, app::Route3dPage::Right, app::Route3dPage::Free})
        page->viewport(v)->zoomToFit();
    save(w, "route3d.png");

    // Formboard, labels (wire markers and connector flags on), drawings, BOM.
    w.selectStage(app::Stage::Formboard);
    settle();
    w.formboardPage()->zoomToFit();
    save(w, "formboard.png");
    core::LabelSettings rules = h.labelRules;
    rules.wireMarker.enabled = true;
    rules.connectorFlag.enabled = true;
    ASSERT_TRUE(label::setRules(doc, rules));
    w.selectStage(app::Stage::Labels);
    save(w, "labels.png");
    w.selectStage(app::Stage::Drawings);
    save(w, "drawings.png");
    w.selectStage(app::Stage::Bom);
    save(w, "bom.png");

    // The assembly sheet at A3, for the drawings chapter.
    app::DrawingSet drawing(session, *w.netlistScene());
    const QPageSize a3(QPageSize::A3);
    QImage sheet(420 * 3, 297 * 3, QImage::Format_RGB32);
    QPainter q(&sheet);
    drawing.paintPage(q, 3.0, 2, a3);
    q.end();
    EXPECT_TRUE(sheet.save(QString::fromStdWString((dir / "sheet-assembly.png").wstring())));
}

TEST(UI_05, WelcomePageUntilAProjectIsOpenAndRecentFiles) {
    QSettings().remove("recent/files");
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    settle();
    EXPECT_TRUE(w.welcomeShown());
    // The examples of the repository are offered.
    auto* examples = w.welcomePage()->findChild<QListWidget*>("welcomeExamples");
    ASSERT_TRUE(examples);
    EXPECT_GE(examples->count(), 3);
    EXPECT_FALSE(examples->item(0)->data(Qt::UserRole).toString().isEmpty());
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    EXPECT_FALSE(w.welcomeShown());
    ASSERT_FALSE(app::recentFiles().isEmpty());
    EXPECT_EQ(QFileInfo(app::recentFiles().front()), QFileInfo(demo.project()));
    w.welcomePage()->refresh();
    auto* recent = w.welcomePage()->findChild<QListWidget*>("welcomeRecent");
    ASSERT_TRUE(recent);
    EXPECT_EQ(recent->item(0)->data(Qt::UserRole).toString(), app::recentFiles().front());
    QSettings().remove("recent/files");
}

TEST(UI_05, FileMenuListsTheRecentFilesAfterARestart) {
    QSettings().remove("recent/files");
    DemoCopy first;
    DemoCopy second;
    const auto recentActions = [](MainWindow& w) {
        auto* menu = w.findChild<QMenu*>("recentMenu");
        EXPECT_TRUE(menu);
        QStringList files;
        if (!menu) return files;
        emit menu->aboutToShow();  // the menu is filled when it opens
        for (QAction* a : menu->actions())
            if (!a->data().toString().isEmpty()) files << a->data().toString();
        return files;
    };
    {
        MainWindow w;
        w.show();
        settle();
        EXPECT_TRUE(recentActions(w).isEmpty());
        ASSERT_TRUE(w.openFile(first.project(), false));
        ASSERT_TRUE(w.openFile(second.project(), false));
        // The same file again, spelt with backslashes (and another case on Windows): no second entry.
        QString again = QDir::toNativeSeparators(first.project());
#ifdef Q_OS_WIN
        again = again.toUpper();
#endif
        ASSERT_TRUE(w.openFile(again, false));
        const QStringList files = recentActions(w);
        ASSERT_EQ(files.size(), 2);
        EXPECT_EQ(QFileInfo(files[0]), QFileInfo(first.project()));  // newest first
        EXPECT_EQ(QFileInfo(files[1]), QFileInfo(second.project()));
    }
    // A new session reads the list back; the menu shows the name with a digit and opens the file.
    MainWindow w;
    w.show();
    settle();
    auto* menu = w.findChild<QMenu*>("recentMenu");
    ASSERT_TRUE(menu);
    ASSERT_EQ(recentActions(w).size(), 2);
    QAction* top = menu->actions().front();
    EXPECT_TRUE(top->text().startsWith("&1 "));
    EXPECT_TRUE(top->text().contains(QFileInfo(first.project()).fileName(), Qt::CaseInsensitive));  // spelt as last opened
    top->trigger();
    settle();
    EXPECT_FALSE(w.welcomeShown());
    EXPECT_EQ(QFileInfo(QString::fromStdWString(w.session().projectFile().wstring())), QFileInfo(first.project()));
    // Clear List empties the menu and the setting.
    emit menu->aboutToShow();
    QAction* clear = menu->findChild<QAction*>("actClearRecent");
    if (!clear)
        for (QAction* a : menu->actions())
            if (a->objectName() == "actClearRecent") clear = a;
    ASSERT_TRUE(clear);
    clear->trigger();
    EXPECT_TRUE(app::recentFiles().isEmpty());
    EXPECT_TRUE(recentActions(w).isEmpty());
}

TEST(UI_05, ManualOpensInTheApplication) {
    ASSERT_FALSE(app::manualFile().empty());
    app::ManualDialog dlg;
    EXPECT_GT(dlg.browser()->document()->characterCount(), 10000);
    EXPECT_TRUE(dlg.showSection("Mouse and keyboard reference"));
    EXPECT_FALSE(dlg.showSection("no such heading anywhere"));
}

TEST(UI_03, StageShortcutsToolsMenuAndStageCommandsInThePalette) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    // Ctrl+3 goes to the 3D stage.
    QAction* toRoute3d = nullptr;
    for (QAction* a : w.findChildren<QAction*>())
        if (a->shortcut() == QKeySequence("Ctrl+3")) toRoute3d = a;
    ASSERT_TRUE(toRoute3d);
    toRoute3d->trigger();
    EXPECT_EQ(w.stageBar()->current(), app::Stage::Route3d);
    // The Tools menu lists the buttons of the stage on screen.
    w.selectStage(app::Stage::Layout);
    emit w.toolsMenu()->aboutToShow();
    QStringList tools;
    for (QAction* a : w.toolsMenu()->actions()) tools << a->text();
    EXPECT_TRUE(tools.contains("Fixed Wire Lengths")) << tools.join(", ").toStdString();
    // The palette offers the buttons of every stage, and running one goes to its stage first.
    QObject owner;
    const QList<QAction*> commands = w.stageCommands(&owner);
    QAction* fitBoard = nullptr;
    for (QAction* a : commands)
        if (app::CommandPalette::label(a) == "Formboard: Fit to Board") fitBoard = a;
    ASSERT_TRUE(fitBoard) << commands.size();
    fitBoard->trigger();
    EXPECT_EQ(w.stageBar()->current(), app::Stage::Formboard);
    app::CommandPalette palette(&w, commands);
    palette.setFilter("formboard peg list");
    EXPECT_EQ(palette.visibleCount(), 1);
}

TEST(UI_06, MessagesAreKeptAndUndoNamesAreTranslatable) {
    DemoCopy demo;
    MainWindow w;
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    ASSERT_FALSE(w.messageLog().isEmpty());
    EXPECT_TRUE(w.messageLog().back().contains("Opened"));
    EXPECT_EQ(app::undoText("Add wire"), "Add wire");  // no translator installed: English
    EXPECT_EQ(app::undoText("Splice into W3"), "Splice into W3");
}

TEST(NET_02, APinSymbolDrawsAWireEvenWithTheMoveTool) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::NetlistScene* s = w.netlistScene();
    auto* doc = w.session().current();
    const core::Id p1 = doc->harness().connectors[0].id, p2 = doc->harness().connectors[1].id;
    ASSERT_FALSE(s->wireTool());
    const auto a = cavityPin(*s, p1, freeCavity(*s, p1), true);
    const auto b = cavityPin(*s, p2, freeCavity(*s, p2), false);
    ASSERT_TRUE(a && b);
    const std::size_t wires = doc->harness().wires.size();
    sceneMouse(s, QEvent::GraphicsSceneMousePress, a->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseMove, b->pos, Qt::LeftButton);
    sceneMouse(s, QEvent::GraphicsSceneMouseRelease, b->pos, Qt::NoButton);
    EXPECT_EQ(doc->harness().wires.size(), wires + 1);
    EXPECT_FALSE(s->wireTool());
}

TEST(UI_05, APartDroppedOnTheCanvasIsPlacedThere) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    auto* view = qobject_cast<app::NetlistView*>(w.netlistScene()->views().front());
    ASSERT_TRUE(view);
    const std::size_t before = w.session().current()->harness().connectors.size();
    emit view->partDropped("DE-9S", QPointF(2000, 2000));
    const auto& connectors = w.session().current()->harness().connectors;
    ASSERT_EQ(connectors.size(), before + 1);
    ASSERT_TRUE(connectors.back().diagram);
    EXPECT_GT(connectors.back().diagram->x, 1500);
    // The wire table says how to start when it is empty.
    EXPECT_FALSE(w.findChildren<app::HarnessTableView*>().front()->placeholder().isEmpty());
}

// Not a check: screenshots of the example projects (examples/), written to $LVDH_EXAMPLE_SHOTS/<example>/<stage>.png.
// Run without QT_QPA_PLATFORM so the 3D stage is drawn:
//   lvdharness_ui_tests --gtest_filter=EXAMPLES.Screenshots
TEST(NET_01, JunctionDotsWhereJoinedWiresBranch) {
    // Example 03: the ground wires leave splice SP1 on one line and branch to five connectors.
    const fs::path examples = fs::path(LVD_TEST_DATA_DIR) / ".." / ".." / "examples";
    const fs::path copy = fs::temp_directory_path() / ("lvdh_junction_" + core::newUuid());
    fs::copy(examples / "03-d38999-multihead", copy, fs::copy_options::recursive);
    {
        MainWindow w;
        w.resize(1500, 900);
        w.show();
        ASSERT_TRUE(w.openFile(QString::fromStdWString((copy / "d38999-multihead.lvdhp").wstring()), false));
        settle();
        const std::vector<QPointF> dots = w.netlistScene()->junctionDots();
        EXPECT_GE(dots.size(), 3u);
        // Each dot is on two wires or more, never on one wire alone (a bend is not a junction).
        auto onPath = [](const QPainterPath& path, QPointF pt) {
            for (int i = 0; i + 1 < path.elementCount(); ++i) {
                const QPainterPath::Element a = path.elementAt(i), b = path.elementAt(i + 1);
                if (!b.isLineTo()) continue;
                const QRectF leg = QRectF(QPointF(a.x, a.y), QPointF(b.x, b.y)).normalized().adjusted(-0.1, -0.1, 0.1, 0.1);
                if (leg.contains(pt)) return true;
            }
            return false;
        };
        for (const QPointF& d : dots) {
            int wires = 0;
            for (QGraphicsItem* it : w.netlistScene()->items())
                if (auto* p = dynamic_cast<QGraphicsPathItem*>(it); p && onPath(p->path(), d)) ++wires;
            EXPECT_GE(wires, 2) << d.x() << "," << d.y();
        }
    }
    std::error_code ec;
    fs::remove_all(copy, ec);
}

TEST(NET_01, WiresOfASpliceBranchFromOneLine) {
    // Example 02: W1, W2 and W3 meet at splice SP1. They share one vertical leg instead of turning at lanes a few
    // pixels apart (which drew a small loop with four dots): a single branch, a single dot.
    const fs::path examples = fs::path(LVD_TEST_DATA_DIR) / ".." / ".." / "examples";
    const fs::path copy = fs::temp_directory_path() / ("lvdh_trunk_" + core::newUuid());
    fs::copy(examples / "02-shielded-sensors", copy, fs::copy_options::recursive);
    {
        MainWindow w;
        w.resize(1500, 900);
        w.show();
        ASSERT_TRUE(w.openFile(QString::fromStdWString((copy / "shielded-sensors.lvdhp").wstring()), false));
        settle();
        app::NetlistScene* s = w.netlistScene();
        EXPECT_EQ(s->junctionDots().size(), 1u);
        const core::Harness& h = w.session().current()->harness();
        std::vector<core::Id> spliced;  // W1, W2, W3
        for (const core::Wire& wire : h.wires)
            if (wire.from.kind == core::Endpoint::Kind::Splice || wire.to.kind == core::Endpoint::Kind::Splice) spliced.push_back(wire.id);
        ASSERT_EQ(spliced.size(), 3u);
        // The vertical leg of each wire is between its second and third point.
        auto sharedLeg = [&] {
            std::optional<double> x;
            for (const core::Id& id : spliced) {
                const std::vector<QPointF> pts = s->wirePolyline(id);
                if (pts.size() != 4 || std::abs(pts[1].x() - pts[2].x()) > 0.01) return false;
                if (x && std::abs(*x - pts[1].x()) > 0.01) return false;
                x = pts[1].x();
            }
            return true;
        };
        EXPECT_TRUE(sharedLeg());
        // Dragging P3 keeps them on one line, while it moves and after.
        const auto p3 = std::find_if(h.connectors.begin(), h.connectors.end(), [](const core::Connector& c) { return c.refdes == "P3"; });
        ASSERT_NE(p3, h.connectors.end());
        const core::Id p3id = p3->id;
        const QPointF before = *s->blockPosition(p3id);
        const QPointF grip = before + QPointF(40, 10);  // on the header
        sceneMouse(s, QEvent::GraphicsSceneMousePress, grip, Qt::LeftButton);
        sceneMouse(s, QEvent::GraphicsSceneMouseMove, grip + QPointF(0, 80), Qt::LeftButton);
        EXPECT_TRUE(sharedLeg());
        sceneMouse(s, QEvent::GraphicsSceneMouseRelease, grip + QPointF(0, 80), Qt::NoButton);
        settle();
        EXPECT_NE(*s->blockPosition(p3id), before);
        EXPECT_TRUE(sharedLeg());
    }
    std::error_code ec;
    fs::remove_all(copy, ec);
}

// ---- AI assistant (AI-01, AI-06) -------------------------------------------------------------------------------------

namespace {

// Runs `program` with `args`, feeding `input`, while the event loop keeps serving (the bridge lives on it).
std::pair<int, QString> runPumped(const QString& program, const QStringList& args, const QByteArray& input, QString* err = nullptr) {
    QProcess p;
    p.start(program, args);
    if (!p.waitForStarted(10000)) return {-1, p.errorString()};
    p.write(input);
    p.closeWriteChannel();
    QElapsedTimer t;
    t.start();
    while (p.state() != QProcess::NotRunning && t.elapsed() < 30000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        p.waitForFinished(10);
    }
    if (err) *err = QString::fromUtf8(p.readAllStandardError());
    return {p.exitCode(), QString::fromUtf8(p.readAllStandardOutput())};
}

}  // namespace

TEST(AI_06, TheCliRelaysToTheOpenDocument) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::AssistantBridge& bridge = w.assistant()->bridge();
    ASSERT_TRUE(bridge.start()) << bridge.errorString().toStdString();
    core::HarnessDocument* doc = w.session().current();
    const std::size_t wires = doc->harness().wires.size();
    const QByteArray session =
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})"
        "\n"
        R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
        "\n"
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"add_wires","arguments":{"wires":[{"from":"P1.4","to":"P2.4","color":"GN"}]}}})"
        "\n"
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"get_selection","arguments":{}}})"
        "\n";
    QString err;
    const auto [rc, out] = runPumped(LVD_CLI_PATH, {"mcp", "--connect", bridge.address(), "--token", bridge.token()}, session, &err);
    EXPECT_EQ(rc, 0) << err.toStdString();
    EXPECT_EQ(out.count('\n'), 3) << out.toStdString();  // no reply to the notification
    EXPECT_TRUE(out.contains("not saved yet")) << out.toStdString();
    EXPECT_TRUE(out.contains("Current harness")) << out.toStdString();
    // The change is in the open document, not in the file, and undoes in one step.
    ASSERT_EQ(doc->harness().wires.size(), wires + 1);
    EXPECT_EQ(doc->harness().wires.back().color, "GN");
    EXPECT_TRUE(doc->modified());
    EXPECT_EQ(core::loadHarnessFile(demo.harnessFile())->wires.size(), wires);
    EXPECT_EQ(w.wireModel()->rowCount(), static_cast<int>(wires + 1));  // the views follow
    doc->undo();
    EXPECT_EQ(doc->harness().wires.size(), wires);
    // A wrong token is refused.
    const auto [rc2, out2] = runPumped(LVD_CLI_PATH, {"mcp", "--connect", bridge.address(), "--token", "nope"}, session, &err);
    EXPECT_NE(rc2, 0);
    EXPECT_TRUE(err.contains("refused")) << err.toStdString();
    EXPECT_EQ(doc->harness().wires.size(), wires);
}

// AI-07: in the application the drawing tools work on the open document, unsaved changes included, and write only
// into the project folder.
TEST(AI_07, DrawingToolsOnTheOpenDocument) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    mcp::Server& server = w.assistant()->bridge().server();
    auto call = [&](const std::string& tool, const std::string& args) {
        const std::string msg = R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":")" + tool + R"(","arguments":)" + args + "}}";
        return server.handle(msg).value_or("");
    };
    EXPECT_NE(call("add_wires", R"({"wires":[{"from":"P1.4","to":"P2.4","color":"GN"}]})").find("not saved yet"), std::string::npos);
    const std::string out = call("export_drawing", R"({"out":"output/w1.dxf","sheets":[2]})");
    EXPECT_EQ(out.find("isError"), std::string::npos) << out;
    const fs::path dxf = fs::path(demo.project().toStdWString()).parent_path() / "output" / "w1-2.dxf";
    ASSERT_TRUE(fs::exists(dxf)) << out;
    std::ifstream in(dxf, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    EXPECT_NE(text.find("GN"), std::string::npos);  // the unsaved wire is on the wire list sheet
    const std::string img = call("render_preview", R"({"sheet":1,"dpi":30})");
    EXPECT_NE(img.find("\"type\":\"image\""), std::string::npos) << img.substr(0, 300);
    EXPECT_NE(img.find("wiring diagram"), std::string::npos);
    EXPECT_NE(call("export_drawing", R"({"out":"../escape.pdf"})").find("inside the project folder"), std::string::npos);
}

TEST(AI_06, ParsesTheAgentsOutput) {
    using K = app::AgentEvent::Kind;
    auto kinds = [](const std::vector<app::AgentEvent>& ev) {
        std::vector<K> k;
        for (const auto& e : ev) k.push_back(e.kind);
        return k;
    };
    auto c1 = app::parseClaudeLine(R"({"type":"system","subtype":"init","session_id":"s1","tools":[]})");
    ASSERT_EQ(kinds(c1), std::vector<K>{K::Session});
    EXPECT_EQ(c1[0].text, "s1");
    auto c2 = app::parseClaudeLine(
        R"({"type":"assistant","message":{"content":[{"type":"text","text":"Adding."},{"type":"tool_use","name":"mcp__lvdharness__add_wires","input":{}}]}})");
    ASSERT_EQ(kinds(c2), (std::vector<K>{K::Text, K::Tool}));
    EXPECT_EQ(c2[1].text, "add_wires");
    EXPECT_EQ(kinds(app::parseClaudeLine(R"({"type":"result","subtype":"success","is_error":false,"result":"ok","session_id":"s1"})")),
              (std::vector<K>{K::Session, K::Done}));
    auto c4 = app::parseClaudeLine(R"({"type":"result","subtype":"error_max_turns","is_error":true,"session_id":"s1"})");
    EXPECT_EQ(c4.back().kind, K::Error);
    EXPECT_TRUE(app::parseClaudeLine("not json").empty());
    EXPECT_TRUE(app::parseClaudeLine(R"([1,2,3])").empty());

    auto x1 = app::parseCodexLine(R"({"type":"thread.started","thread_id":"t9"})");
    ASSERT_EQ(kinds(x1), std::vector<K>{K::Session});
    EXPECT_EQ(x1[0].text, "t9");
    EXPECT_EQ(app::parseCodexLine(R"({"type":"item.started","item":{"type":"mcp_tool_call","server":"lvdharness","tool":"run_checks"}})")[0].text,
              "run_checks");
    EXPECT_EQ(app::parseCodexLine(R"({"type":"item.completed","item":{"type":"agent_message","text":"Done."}})")[0].text, "Done.");
    EXPECT_EQ(kinds(app::parseCodexLine(R"({"type":"turn.completed","usage":{}})")), std::vector<K>{K::Done});
    EXPECT_EQ(kinds(app::parseCodexLine(R"({"type":"turn.failed","error":{"message":"quota"}})")), std::vector<K>{K::Error});
    EXPECT_EQ(app::parseCodexLine(R"({"id":"0","msg":{"type":"agent_message","message":"Old format."}})")[0].text, "Old format.");
    EXPECT_TRUE(app::parseCodexLine(R"({"type":"item.completed","item":{"type":"reasoning","text":"hmm"}})").empty());
}

// IO-08: the connection list workbook from the application: HEADER and connections sheets, twisted pair polarity,
// translated texts.
TEST(IO_08, ExportsTheConnectionList) {
    DemoCopy demo;
    MainWindow w;
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    const fs::path out = fs::temp_directory_path() / ("lvdh_conn_" + core::newUuid() + ".xlsx");
    auto r = w.exportConnectionList(QString::fromStdWString(out.wstring()));
    ASSERT_TRUE(r) << r.error().message;
    auto sheets = table::readSheetsFile(out);
    ASSERT_TRUE(sheets) << sheets.error().message;
    ASSERT_EQ(sheets->size(), 2u);
    EXPECT_EQ((*sheets)[0].name, "HEADER");
    EXPECT_EQ((*sheets)[1].name, "CONNECTIONS");
    bool header = false, pair = false;
    for (const auto& row : (*sheets)[1].rows) {
        if (row.size() > 5 && row[0] == "ID" && row[3] == "Ref" && row[5] == "Pin") header = true;
        if (row.size() > 11 && row[4] == "Pos." && row[11] == "RS422_TX+") pair = true;  // the demo's shielded pair
    }
    EXPECT_TRUE(header);
    EXPECT_TRUE(pair);
    fs::remove(out);
}

// Tool, not a test: LVDH_EXPORT_PROJECT=<file.lvdhp> and LVDH_EXPORT_DIR=<folder> export, for every harness of the
// project, the drawing set as PDF and DXF (A3) and the connection list workbook (used to check the outputs in CAD).
TEST(TOOLS, ExportProjectOutputs) {
    const QString project = qEnvironmentVariable("LVDH_EXPORT_PROJECT"), dir = qEnvironmentVariable("LVDH_EXPORT_DIR");
    if (project.isEmpty() || dir.isEmpty()) GTEST_SKIP() << "set LVDH_EXPORT_PROJECT and LVDH_EXPORT_DIR";
    MainWindow w;
    ASSERT_TRUE(w.openFile(project, false));
    settle();
    QDir().mkpath(dir);
    for (int i = 0; i < w.session().harnessCount(); ++i) {
        w.session().setCurrentIndex(i);
        settle();
        const QString base = QDir(dir).filePath(QString::fromStdWString(w.session().harnessFile(i).stem().wstring()));
        app::DrawingSet drawing(w.session(), *w.netlistScene());
        auto pdf = drawing.exportPdf(base + ".pdf", QPageSize(QPageSize::A3));
        ASSERT_TRUE(pdf) << pdf.error().message;
        auto dxf = drawing.exportDxf(base + ".dxf", QPageSize(QPageSize::A3));
        ASSERT_TRUE(dxf) << dxf.error().message;
        auto xlsx = w.exportConnectionList(base + "_connections.xlsx");
        ASSERT_TRUE(xlsx) << xlsx.error().message;
    }
}

// Tool, not a test: LVDH_SHOT_PROJECT=<file.lvdhp> and LVDH_SHOT_DIR=<folder> save the window on the Layout and
// 3D Route stages for every harness, switching harness as the user does (3D needs a real GPU platform).
TEST(TOOLS, StageShotsPerHarness) {
    const QString project = qEnvironmentVariable("LVDH_SHOT_PROJECT"), dir = qEnvironmentVariable("LVDH_SHOT_DIR");
    if (project.isEmpty() || dir.isEmpty()) GTEST_SKIP() << "set LVDH_SHOT_PROJECT and LVDH_SHOT_DIR";
    MainWindow w;
    w.resize(1600, 1000);
    w.show();
    ASSERT_TRUE(w.openFile(project, false));
    settle();
    QDir().mkpath(dir);
    for (const auto stage : {app::Stage::Layout, app::Stage::Route3d}) {
        w.selectStage(stage);
        settle();
        for (int i = 0; i < w.session().harnessCount(); ++i) {
            w.session().setCurrentIndex(i);
            for (int k = 0; k < 20; ++k) settle();
            const QString name = QString::fromStdWString(w.session().harnessFile(i).stem().wstring());
            w.grab().save(QDir(dir).filePath(QString("%1_%2.png").arg(stage == app::Stage::Layout ? "layout" : "3d", name)));
        }
    }
}

// AI-06: Claude Code installed only with the VS Code extension or the Claude desktop app (not on the PATH) is found,
// the newest copy first; the native installer wins over the bundled copies.
TEST(AI_06, FindsAgentsOutsideThePath) {
#ifdef Q_OS_WIN
    const QString exe = ".exe";
#else
    const QString exe;
#endif
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString home = tmp.filePath("home"), local = tmp.filePath("local"), roaming = tmp.filePath("roaming");
    auto touch = [](const QString& f) {
        QDir().mkpath(QFileInfo(f).absolutePath());
        QFile file(f);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    };
    auto native = [](const QString& f) { return QDir::toNativeSeparators(f); };
    EXPECT_TRUE(app::agentLocations("claude", home, local, roaming).isEmpty());

    const QString ext = home + "/.vscode/extensions/anthropic.claude-code-";
    touch(ext + "2.1.9-win32-x64/resources/native-binary/claude" + exe);
    touch(ext + "2.1.10-win32-x64/resources/native-binary/claude" + exe);  // 2.1.10 is newer than 2.1.9
    QDir().mkpath(ext + "2.1.11-win32-x64/resources");                      // half-removed: no binary
    const QString desktop = local + "/Claude-Data/claude_abc123/claude-code/2.1.8/1e0f0968/claude.exe";
    touch(desktop);
    QStringList found = app::agentLocations("claude", home, local, roaming);
    ASSERT_GE(found.size(), 2);
    EXPECT_EQ(found[0], native(ext + "2.1.10-win32-x64/resources/native-binary/claude" + exe));
    EXPECT_EQ(found[1], native(ext + "2.1.9-win32-x64/resources/native-binary/claude" + exe));
#ifdef Q_OS_WIN
    EXPECT_EQ(found.size(), 3);
    EXPECT_EQ(found[2], native(desktop));
#endif

    touch(home + "/.local/bin/claude" + exe);
    found = app::agentLocations("claude", home, local, roaming);
    EXPECT_EQ(found.first(), native(home + "/.local/bin/claude" + exe));
    EXPECT_TRUE(app::agentLocations("codex", home, local, roaming).isEmpty());
}

TEST(AI_06, AgentCommandLines) {
    const app::AgentInfo claude{"claude", "Claude Code", "C:/bin/claude.exe", app::AgentInfo::Format::Claude, {}};
    auto c = app::agentCall(claude, "add a wire", "ctx", "C:/lvd/lvdharness-cli.exe", "\\\\.\\pipe\\x", "tok", "", "C:/tmp/m.json");
    EXPECT_EQ(c.program, "C:/bin/claude.exe");
    EXPECT_TRUE(c.arguments.contains("-p"));
    EXPECT_EQ(c.arguments.at(c.arguments.indexOf("--mcp-config") + 1), "C:/tmp/m.json");
    EXPECT_EQ(c.arguments.at(c.arguments.indexOf("--allowedTools") + 1), "mcp__lvdharness");
    EXPECT_TRUE(c.arguments.at(c.arguments.indexOf("--disallowedTools") + 1).contains("Bash"));
    EXPECT_FALSE(c.arguments.contains("--resume"));
    EXPECT_EQ(c.input, QByteArray("add a wire"));
    c = app::agentCall(claude, "more", "ctx", "cli", "addr", "tok", "s1", "m.json");
    EXPECT_EQ(c.arguments.at(c.arguments.indexOf("--resume") + 1), "s1");

    const app::AgentInfo codex{"codex", "Codex", "codex", app::AgentInfo::Format::Codex, {}};
    auto x = app::agentCall(codex, "check it", "ctx", "C:\\lvd\\lvdharness-cli.exe", "\\\\.\\pipe\\x", "tok", "", "");
    EXPECT_EQ(x.arguments.first(), "exec");
    EXPECT_TRUE(x.arguments.contains("--json"));
    EXPECT_TRUE(x.arguments.contains("mcp_servers.lvdharness.command='C:\\lvd\\lvdharness-cli.exe'"));
    EXPECT_TRUE(x.arguments.contains("mcp_servers.lvdharness.args=['mcp','--connect','\\\\.\\pipe\\x','--token','tok']"));
    EXPECT_EQ(x.arguments.last(), "-");
    EXPECT_TRUE(x.input.startsWith("ctx"));
    x = app::agentCall(codex, "again", "ctx", "cli", "addr", "tok", "t9", "");
    EXPECT_EQ(x.arguments.at(1), "resume");
    EXPECT_EQ(x.arguments.at(2), "t9");
}

TEST(AI_01, TheAssistantIsOffUntilTurnedOnAndChatsWithAnAgent) {
    DemoCopy demo;
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    ASSERT_TRUE(w.openFile(demo.project(), false));
    settle();
    app::AssistantPanel* panel = w.assistant();
    ASSERT_NE(panel, nullptr);
    panel->setAssistantOn(false);
    w.showAssistant();
    settle();
    auto* dock = w.findChild<QDockWidget*>("assistantDock");
    ASSERT_NE(dock, nullptr);
    EXPECT_TRUE(dock->isVisible());
    auto* enable = panel->findChild<QPushButton*>("assistantEnable");
    ASSERT_NE(enable, nullptr);
    EXPECT_TRUE(enable->isVisible());  // AI-01: off, with the explanation
    panel->setAssistantOn(true);
    settle();
    EXPECT_FALSE(enable->isVisible());

    // A fake agent: CMake prints a recorded Claude Code stream.
    const fs::path stream = demo.dir() / "stream.jsonl";
    {
        std::ofstream f(stream, std::ios::binary);
        f << R"({"type":"system","subtype":"init","session_id":"s42"})" << "\n"
          << R"({"type":"assistant","message":{"content":[{"type":"tool_use","name":"mcp__lvdharness__run_checks","input":{}}]}})" << "\n"
          << R"({"type":"assistant","message":{"content":[{"type":"text","text":"The harness has **no errors**."}]}})" << "\n"
          << R"({"type":"result","subtype":"success","is_error":false,"result":"done","session_id":"s42"})" << "\n";
    }
    panel->setAgents({{"fake", "Fake agent", LVD_CMAKE_COMMAND, app::AgentInfo::Format::Claude,
                       {"-E", "cat", QString::fromStdWString(stream.wstring())}}});
    bool done = false;
    QObject::connect(panel, &app::AssistantPanel::turnFinished, [&] { done = true; });
    ASSERT_TRUE(panel->send("Any problems?"));
    EXPECT_TRUE(panel->isRunning() || done);
    EXPECT_FALSE(panel->send("again"));  // one turn at a time
    QElapsedTimer t;
    t.start();
    while (!done && t.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    ASSERT_TRUE(done);
    EXPECT_FALSE(panel->isRunning());
    const QString text = panel->transcript();
    EXPECT_TRUE(text.contains("Any problems?")) << text.toStdString();
    EXPECT_TRUE(text.contains("run_checks")) << text.toStdString();
    EXPECT_TRUE(text.contains("no errors")) << text.toStdString();
    EXPECT_TRUE(panel->bridge().isListening());

    // An agent that cannot start reports it.
    done = false;
    panel->setAgents({{"fake", "Missing", "C:/no/such/agent.exe", app::AgentInfo::Format::Claude, {}}});
    ASSERT_TRUE(panel->send("hello"));
    t.restart();
    while (!done && t.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    EXPECT_TRUE(panel->transcript().contains("could not be started")) << panel->transcript().toStdString();
    panel->newConversation();
    EXPECT_TRUE(panel->transcript().isEmpty());
    // The panel stays open across stages until the user closes it.
    for (QAction* a : w.findChildren<QAction*>())
        if (a->shortcut() == QKeySequence("Ctrl+2")) a->trigger();
    settle();
    EXPECT_EQ(w.stageBar()->current(), app::Stage::Layout);
    EXPECT_TRUE(dock->isVisible());
    dock->close();
    for (QAction* a : w.findChildren<QAction*>())
        if (a->shortcut() == QKeySequence("Ctrl+1")) a->trigger();
    settle();
    EXPECT_FALSE(dock->isVisible());
    panel->setAssistantOn(false);
}

TEST(EXAMPLES, Screenshots) {
    const QString dirText = qEnvironmentVariable("LVDH_EXAMPLE_SHOTS");
    if (dirText.isEmpty()) GTEST_SKIP() << "set LVDH_EXAMPLE_SHOTS=<folder> to write the example screenshots";
    const fs::path out(dirText.toStdWString());
    const fs::path examples = fs::path(LVD_TEST_DATA_DIR) / ".." / ".." / "examples";
    struct Example {
        const char* folder;
        const char* project;
    };
    for (const Example& e : {Example{"01-db9-straight", "db9-straight.lvdhp"},
                             Example{"02-shielded-sensors", "shielded-sensors.lvdhp"},
                             Example{"03-d38999-multihead", "d38999-multihead.lvdhp"},
                             Example{"04-flat-cable-and-sensors", "flat-cable-and-sensors.lvdhp"}}) {
        // Work on a copy: opening a project may create its library folder.
        const fs::path copy = fs::temp_directory_path() / ("lvdh_example_" + core::newUuid());
        fs::copy(examples / e.folder, copy, fs::copy_options::recursive);
        const fs::path dir = out / e.folder;
        fs::create_directories(dir);
        {
            MainWindow w;
            w.resize(1500, 900);
            w.show();
            ASSERT_TRUE(w.openFile(QString::fromStdWString((copy / e.project).wstring()), false)) << e.folder;
            auto save = [&](const char* name) {
                settle();
                EXPECT_TRUE(w.grab().save(QString::fromStdWString((dir / name).wstring()))) << name;
            };
            settle();
            for (QGraphicsView* v : w.netlistScene()->views())
                if (auto* nv = qobject_cast<app::NetlistView*>(v)) nv->zoomToFit();
            save("netlist.png");
            // LVDH_NETLIST_DETAIL=<folder>: the whole diagram at 3x, to look at the text placement.
            if (const QString detail = qEnvironmentVariable("LVDH_NETLIST_DETAIL"); !detail.isEmpty()) {
                const QRectF r = w.netlistScene()->itemsBoundingRect().adjusted(-10, -10, 10, 10);
                QImage img((r.size() * 3).toSize(), QImage::Format_ARGB32);
                img.fill(Qt::white);
                QPainter painter(&img);
                w.netlistScene()->clearSelection();
                w.netlistScene()->render(&painter, QRectF(QPointF(0, 0), r.size() * 3), r);
                painter.end();
                EXPECT_TRUE(img.save(detail + "/" + e.folder + ".png"));
            }
            w.selectStage(app::Stage::Layout);
            settle();
            w.layoutPage()->zoomToFit();
            save("layout.png");
            w.selectStage(app::Stage::Route3d);
            settle();
            for (auto v : {app::Route3dPage::Top, app::Route3dPage::Front, app::Route3dPage::Right,
                           app::Route3dPage::Free})
                w.route3dPage()->viewport(v)->zoomToFit();
            save("route3d.png");
            w.selectStage(app::Stage::Formboard);
            settle();
            w.formboardPage()->zoomToFit();
            save("formboard.png");
        }
        std::error_code ec;
        fs::remove_all(copy, ec);
    }
}

TEST(UI_01, AMaximizedWindowOpensAFileRightAfterStartingAgain) {
    // As main() does: the window shown, a file opened at once (before any event), closed (layouts saved), and the
    // same again. With a maximized window the stage layout used to be restored before the window had its size, and
    // Qt's dock layout crashed on the second start. Needs a real platform to maximize; offscreen it just passes.
    for (const char* key : {"window/v2", "window/state", "window/geometry", "window/assistant"}) QSettings().remove(key);
    DemoCopy demo;
    for (int run = 1; run <= 3; ++run) {
        MainWindow w;
        if (run == 1) w.showMaximized();
        else w.show();  // the saved geometry is maximized
        ASSERT_TRUE(w.openFile(demo.project(), false)) << run;
        settle();
        if (w.session().modified()) ASSERT_TRUE(w.save());
        EXPECT_TRUE(w.close());
    }
    for (const char* key : {"window/v2", "window/state", "window/geometry", "window/assistant"}) QSettings().remove(key);
}
int main(int argc, char** argv) {
#ifdef _WIN32
    // A failed assertion must end the test run, not open a dialog that blocks ctest until its timeout.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    QApplication app(argc, argv);
    QApplication::setOrganizationName("LVD Systems");
    QApplication::setApplicationName("lvdHarness-tests");  // keep the user's settings untouched
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

// AI-12: an agent started outside lvdHarness (Claude Code registered with `mcp --connect auto`) finds the open
// documents by itself once the user lets it, its changes are selected in the views, and it is told how to connect
// while it may not.
TEST(AI_12, ExternalAgentsConnectThroughTheSessionFile) {
    const QDir tmp(QDir::temp().filePath("lvdh_ai12_" + QUuid::createUuid().toString(QUuid::WithoutBraces)));
    const QString file = tmp.filePath("agent-session.json");
    const QByteArray previous = qgetenv("LVDHARNESS_AGENT_SESSION");
    qputenv("LVDHARNESS_AGENT_SESSION", file.toUtf8());
    DemoCopy demo;
    {
        MainWindow w;
        ASSERT_TRUE(w.openFile(demo.project(), false));
        settle();
        app::AssistantPanel* panel = w.assistant();
        panel->setAssistantOn(true);
        panel->setExternalAgentsAllowed(false);
        core::HarnessDocument* doc = w.session().current();
        const std::size_t wires = doc->harness().wires.size();
        const QByteArray session =
            R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})"
            "\n"
            R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"add_wires","arguments":{"wires":[{"from":"P1.4","to":"P2.4","color":"GN"}]}}})"
            "\n"
            R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"get_selection","arguments":{}}})"
            "\n";
        QString err;
        // Not allowed: the agent is told what to turn on, nothing changes.
        auto [rc, out] = runPumped(LVD_CLI_PATH, {"mcp", "--connect", "auto"}, session, &err);
        EXPECT_EQ(rc, 0) << err.toStdString();
        EXPECT_TRUE(out.contains("Let agents started outside lvdHarness connect")) << out.toStdString();
        EXPECT_EQ(doc->harness().wires.size(), wires);
        EXPECT_FALSE(QFile::exists(file));

        // Allowed: the session file appears and the same command reaches the open document.
        panel->setExternalAgentsAllowed(true);
        ASSERT_TRUE(QFile::exists(file));
        std::tie(rc, out) = runPumped(LVD_CLI_PATH, {"mcp", "--connect", "auto"}, session, &err);
        EXPECT_EQ(rc, 0) << err.toStdString();
        ASSERT_EQ(doc->harness().wires.size(), wires + 1) << out.toStdString();
        EXPECT_TRUE(out.contains("not saved yet")) << out.toStdString();
        // The new wire is selected for the user to see; it is not reported as the user's own selection.
        ASSERT_EQ(w.selection().ids().size(), 1u);
        EXPECT_EQ(w.selection().ids()[0], doc->harness().wires.back().id);
        EXPECT_TRUE(out.contains("Selected: nothing")) << out.toStdString();
        EXPECT_FALSE(panel->findChild<QPushButton*>("assistantRegister") == nullptr);

        // Turned off again: the file goes, and so does the connection for the next agent.
        panel->setExternalAgentsAllowed(false);
        EXPECT_FALSE(QFile::exists(file));
        panel->setExternalAgentsAllowed(true);
        EXPECT_TRUE(QFile::exists(file));
        panel->setAssistantOn(false);
        EXPECT_FALSE(QFile::exists(file));
        QSettings().remove("assistant/external");
    }
    EXPECT_FALSE(QFile::exists(file));
    if (previous.isEmpty()) qunsetenv("LVDHARNESS_AGENT_SESSION");
    else qputenv("LVDHARNESS_AGENT_SESSION", previous);
    QDir(tmp).removeRecursively();
}
