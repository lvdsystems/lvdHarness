// SPDX-License-Identifier: Apache-2.0
#pragma once
// Smaller pieces of the main window: the stage bar (layout B, D-12), the problems list (CHK-01) and the
// properties panel.

#include <QAbstractTableModel>
#include <QWidget>

#include <optional>
#include <vector>

#include "core/harness.h"
#include "core/validate.h"
#include "lib/part.h"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QTableWidget;
class QTimer;
class QToolButton;
class QStackedWidget;

namespace lvd::app {

class Session;
class Selection;
class FaceView;

enum class Stage { Netlist, Layout, Route3d, Formboard, Labels, Drawings, Bom, Count };

class StageBar final : public QWidget {
    Q_OBJECT

public:
    explicit StageBar(QWidget* parent = nullptr);
    void setStatus(Stage stage, const QString& text);
    void setCurrent(Stage stage);
    Stage current() const { return m_current; }

signals:
    void stageSelected(lvd::app::Stage stage);

private:
    QButtonGroup* m_group = nullptr;
    std::vector<QToolButton*> m_buttons;
    std::vector<QString> m_titles;
    Stage m_current = Stage::Netlist;
};

// Results of checks::run on the current harness, refreshed shortly after every change.
class ProblemsModel final : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column { Severity, Code, Message, ColumnCount };

    explicit ProblemsModel(Session& session, QObject* parent = nullptr);
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;

    const core::Issue* issue(int row) const;
    int errors() const { return m_errors; }
    int warnings() const { return m_warnings; }
    void recheckNow();

signals:
    void countsChanged(int errors, int warnings);

private:
    Session& m_session;
    QTimer* m_timer = nullptr;
    std::vector<core::Issue> m_issues;
    int m_errors = 0;
    int m_warnings = 0;
};

// Properties of the selected object: a connector (reference, part, face view coloured by wire colours) or a
// short description of anything else.
class PropertiesPanel final : public QWidget {
    Q_OBJECT

public:
    PropertiesPanel(Session& session, Selection& selection, QWidget* parent = nullptr);

signals:
    void message(const QString& text);

private:
    void refresh();
    void commitConnector();
    void fillCavities(const core::Harness& h, const core::Connector& c, const lib::ConnectorDef* def);
    // Sets contact and/or treatment of cavities of the shown connector as one undo step.
    void applyCavities(const std::vector<std::string>& cavities, const std::optional<core::PartRef>& contact,
                       std::optional<core::CavityTreatment> treatment);

    Session& m_session;
    Selection& m_selection;
    QStackedWidget* m_pages = nullptr;
    QLabel* m_summary = nullptr;
    QLineEdit* m_refdes = nullptr;
    QLineEdit* m_part = nullptr;
    QComboBox* m_mate = nullptr;
    QLabel* m_partInfo = nullptr;
    FaceView* m_face = nullptr;
    QTableWidget* m_cavities = nullptr;
    QLineEdit* m_bulkContact = nullptr;
    std::string m_connectorId;
    // Splice, terminal or component (NET-10..12).
    void commitTermination();
    QLabel* m_termTitle = nullptr;
    QLineEdit* m_termName = nullptr;
    QComboBox* m_termKind = nullptr;
    QLineEdit* m_termPart = nullptr;
    QLineEdit* m_termValue = nullptr;
    QLineEdit* m_termNotes = nullptr;
    QLabel* m_termInfo = nullptr;
    QFormLayout* m_termForm = nullptr;
    std::string m_termId;
    // Cable and shield terminations (NET-06, NET-07).
    void commitCable();
    // Read-only summaries for the topology objects (layout, 3D, formboard stages).
    QString topologyText(const core::Harness& h, const core::Node& n) const;
    QString topologyText(const core::Harness& h, const core::Segment& s) const;
    QString partOnBundleText(const core::Harness& h, const core::Id& id) const;
    QLabel* m_cableTitle = nullptr;
    QLineEdit* m_cableName = nullptr;
    QLineEdit* m_cablePart = nullptr;
    QComboBox* m_cableKind = nullptr;   // NET-08: twisted pair, coax...
    QLineEdit* m_impedance = nullptr;   // ohm, empty = not specified
    QComboBox* m_cableIn = nullptr;  // outer cable (NET-06 nested cables)
    QCheckBox* m_shield = nullptr;
    QComboBox* m_shieldTerm[2] = {};
    QLineEdit* m_shieldTo[2] = {};
    QLabel* m_cableInfo = nullptr;
    std::string m_cableId;

public:
    QCheckBox* shieldBox() { return m_shield; }
    QComboBox* outerCableCombo() { return m_cableIn; }
    QComboBox* cableKindCombo() { return m_cableKind; }
    QLineEdit* impedanceEdit() { return m_impedance; }
    QComboBox* shieldTermination(int end) { return m_shieldTerm[end]; }
    QLineEdit* shieldDrain(int end) { return m_shieldTo[end]; }

private:

public:
    // The splice/terminal/component editor, for tests.
    QLineEdit* terminationName() { return m_termName; }
    QComboBox* terminationKind() { return m_termKind; }
    QComboBox* mateCombo() { return m_mate; }
    QLineEdit* terminationPart() { return m_termPart; }
    QLineEdit* terminationValue() { return m_termValue; }

private:
    bool m_filling = false;

public:
    QTableWidget* cavityTable() { return m_cavities; }
    void setContactForRows(const QList<int>& rows, const QString& partNumber);
    // LIB-12 "Use" of a contact from the library: into the cavities selected in the table of the connector shown or,
    // with none selected, into its wired cavities that have no contact yet. A contact of the other gender is refused;
    // cavities of another contact size are left out. One undo step; returns how many cavities got it.
    int assignContact(const lib::Part& contact);
    // NET-16: adds an accessory (backshell, boot, dust cap, jackposts...) to the connector shown; one undo step.
    // Connectors, contacts, wires and cables are refused. Returns false with a message when it cannot.
    bool addAccessory(const lib::Part& part);
    bool addAccessory(const QString& partNumber);
    // Removes the accessory at `row` of the list; one undo step.
    bool removeAccessory(int row);
    QListWidget* accessoryList() { return m_accessories; }

private:
    QListWidget* m_accessories = nullptr;
    QLineEdit* m_accessoryEdit = nullptr;
    void fillAccessories(const core::Connector& c);
    bool setAccessories(std::vector<core::PartRef> accessories);
};

}  // namespace lvd::app
