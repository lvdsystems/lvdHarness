// SPDX-License-Identifier: Apache-2.0
#pragma once
// Part editor (LIB-12, BOM-04): creates a library part from a template (a copy of any library part, e.g. a generic
// connector or a catalogue part) or from scratch, characterises it (identity, internal and manufacturer part numbers,
// connector face and cavities), and saves it into the shared company library or the project's own library, where it
// is found by its internal part number like any other part.

#include <QDialog>

#include <filesystem>
#include <optional>

#include "lib/part.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QTableWidget;

namespace lvd::app {

class FaceView;
class Session;

class PartEditorDialog final : public QDialog {
    Q_OBJECT

public:
    // New part: `start` is the template (its internal part number is cleared; a generic template also loses its
    // placeholder part number and flag). Editing: `start` is a company or project record, saved back where it is.
    PartEditorDialog(Session& session, lib::Part start, bool editing, QWidget* parent = nullptr);

    // A blank connector to start from scratch.
    static lib::Part blankConnector();
    // A blank part of any kind (a connector gets an empty connector definition).
    static lib::Part blank(lib::PartKind kind);

    // Fills the cavity table with a grid (pin numbering left to right, top row first; sockets mirrored).
    void fillGrid(int rows, int columns, double pitch, bool letters);
    // Checks and writes the part; false with the reason in status() when it cannot.
    bool save();
    QString status() const;
    QString savedKey() const { return m_savedKey; }
    // The part as currently entered (for the preview and tests).
    lib::Part currentPart() const;

private:
    void buildUi();
    void load(const lib::Part& p);
    void refreshPreview();
    void addCavityRow(const lib::Cavity& c);
    void kindChanged();
    void gridDialog();
    // Properties of the kind (LIB-12): typed fields for the attributes the tool reads (contact wire range, strip
    // length and tools; wire gauge, colour, outer diameter; cable conductors, shield...). Other attributes are kept.
    void buildProperties();
    // Writes the values of the property fields into `attributes` (replacing those keys); returns the first error.
    QString readProperties(core::Json& attributes) const;

    Session& m_session;
    lib::Part m_start;
    bool m_editing = false;
    QString m_savedKey;
    core::Json m_attributes = core::Json::object();  // attributes being edited, without "status"
    lib::PartKind m_propertiesKind = lib::PartKind::Other;
    QGroupBox* m_propertiesBox = nullptr;
    struct Field {
        std::string key;
        int type = 0;
        QString label;
        QWidget* widget = nullptr;
        QWidget* second = nullptr;  // AWG range: the upper end
        bool keep = false;          // the attribute has a value of another type: kept while the field stays empty
    };
    std::vector<Field> m_fields;

    QComboBox* m_kind = nullptr;
    QLineEdit* m_internalPn = nullptr;
    QLineEdit* m_description = nullptr;
    QLineEdit* m_family = nullptr;
    QLineEdit* m_manufacturer = nullptr;
    QLineEdit* m_mpn = nullptr;
    QTableWidget* m_otherMpns = nullptr;
    QLineEdit* m_datasheet = nullptr;
    QComboBox* m_status = nullptr;
    QGroupBox* m_connectorBox = nullptr;
    QComboBox* m_gender = nullptr;
    QLineEdit* m_shell = nullptr;
    QComboBox* m_faceShape = nullptr;
    QDoubleSpinBox* m_faceWidth = nullptr;
    QDoubleSpinBox* m_faceHeight = nullptr;
    QTableWidget* m_cavities = nullptr;
    QCheckBox* m_keepBody = nullptr;
    FaceView* m_face = nullptr;
    QComboBox* m_destination = nullptr;
    QLabel* m_message = nullptr;
};

}  // namespace lvd::app
