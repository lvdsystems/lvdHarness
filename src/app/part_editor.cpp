// SPDX-License-Identifier: Apache-2.0
#include "app/part_editor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

#include "app/library_dock.h"
#include "app/session.h"
#include "lib/library.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

std::string str(const QString& s) {
    return s.trimmed().toStdString();
}

constexpr int kRoleFile = Qt::UserRole + 1;  // destination: the record file being edited
constexpr int kRoleDir = Qt::UserRole + 2;   // destination: a library folder

constexpr lib::PartKind kKinds[] = {lib::PartKind::Connector, lib::PartKind::Contact,    lib::PartKind::Wire,     lib::PartKind::Cable,
                                    lib::PartKind::Backshell, lib::PartKind::Accessory,  lib::PartKind::Splice,   lib::PartKind::Terminal,
                                    lib::PartKind::Covering,  lib::PartKind::Label,      lib::PartKind::Consumable, lib::PartKind::Other};

// A number typed in the user's locale or with '.'; nullopt when empty or not a number.
std::optional<double> number(const QString& text) {
    const QString t = text.trimmed();
    if (t.isEmpty()) return std::nullopt;
    bool ok = false;
    double v = QLocale().toDouble(t, &ok);
    if (!ok) v = t.toDouble(&ok);
    if (!ok || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString numberText(double v) {
    return QLocale().toString(v, 'g', 10);
}

enum Col { Name, X, Y, Size, AwgMin, AwgMax };

// ---- properties per kind ----

enum FieldType { Text, Number, Integer, Awg, AwgRange, Bool, Gender, TextList };

struct FieldDef {
    const char* key;
    const char* label;  // translated in the dialog's context
    FieldType type;
};

// The attributes the tool reads (docs/formats/library.md), per kind.
constexpr FieldDef kContactFields[] = {
    {"size", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Contact size:"), Text},
    {"gender", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Gender:"), Gender},
    {"awg", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Wire range (AWG):"), AwgRange},
    {"strip_mm", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Strip length (mm):"), Number},
    {"crimp_tool", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Crimp tool:"), Text},
    {"positioner", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Positioner / die:"), Text},
    {"max_wires", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Wires per contact:"), Integer},
    {"uom", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Unit of measure:"), Text},
};
constexpr FieldDef kWireFields[] = {
    {"awg", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Gauge (AWG):"), Awg},
    {"area_mm2", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Cross-section (mm2):"), Number},
    {"color", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Colour code:"), Text},
    {"od_mm", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Outer diameter (mm):"), Number},
    {"insulation", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Insulation:"), Text},
    {"conductor", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Conductor:"), Text},
    {"conductor_class", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Conductor class (IEC 60228):"), Integer},
    {"r_ohm_km", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Resistance (ohm/km):"), Number},
    {"temperature_max_c", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Maximum temperature (C):"), Number},
    {"voltage_v", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Voltage rating (V):"), Number},
    {"min_bend_ratio", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Minimum bend radius (x OD):"), Number},
};
constexpr FieldDef kCableFields[] = {
    {"conductors", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Conductors:"), Integer},
    {"awg", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Core gauge (AWG):"), Awg},
    {"core_colors", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Core colours (comma separated):"), TextList},
    {"shield", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Shielded"), Bool},
    {"jacket", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Jacket:"), Text},
    {"od_mm", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Outer diameter (mm):"), Number},
    {"temperature_max_c", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Maximum temperature (C):"), Number},
    {"min_bend_ratio", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Minimum bend radius (x OD):"), Number},
};
constexpr FieldDef kCountedFields[] = {
    {"uom", QT_TRANSLATE_NOOP("lvd::app::PartEditorDialog", "Unit of measure:"), Text},
};

std::span<const FieldDef> fieldsOf(lib::PartKind k) {
    switch (k) {
        case lib::PartKind::Contact: return kContactFields;
        case lib::PartKind::Wire: return kWireFields;
        case lib::PartKind::Cable: return kCableFields;
        case lib::PartKind::Connector: return {};
        default: return kCountedFields;
    }
}

// The object without `key`, then with it set to `value` when given (Json::set appends).
void put(core::Json& o, const std::string& key, std::optional<core::Json> value) {
    core::Json out = core::Json::object();
    for (const auto& [k, v] : o.members())
        if (k != key) out.set(k, v);
    if (value) out.set(key, std::move(*value));
    o = std::move(out);
}

QString awgText(double v) {
    const double r = std::round(v);
    if (std::fabs(v - r) < 1e-9 && r <= 0) return QString("%1/0").arg(static_cast<int>(1 - r));  // 0 = 1/0 ... -3 = 4/0
    return numberText(v);
}

std::optional<double> awgValue(const QString& text) {
    if (auto a = lib::parseAwg(text.trimmed().toStdString())) return a;
    const auto n = number(text);
    if (n && *n >= -3 && *n <= 60) return n;
    return std::nullopt;
}

}  // namespace

lib::Part PartEditorDialog::blankConnector() {
    return blank(lib::PartKind::Connector);
}

lib::Part PartEditorDialog::blank(lib::PartKind kind) {
    lib::Part p;
    p.kind = kind;
    if (kind == lib::PartKind::Connector) {
        p.connector = lib::ConnectorDef{};
        p.connector->gender = "pin";
        p.connector->face.shape = "rectangular";
    }
    return p;
}

PartEditorDialog::PartEditorDialog(Session& session, lib::Part start, bool editing, QWidget* parent)
    : QDialog(parent), m_session(session), m_start(std::move(start)), m_editing(editing) {
    if (!m_editing) {
        // A new part: it gets its own internal part number; a generic template is no longer generic.
        m_start.internalPn.clear();
        if (m_start.attributes.boolean("generic", false)) {
            m_start.mpn.clear();
            m_start.manufacturer.clear();
            core::Json a = core::Json::object();
            for (const auto& [k, v] : m_start.attributes.members())
                if (k != "generic") a.set(k, v);
            m_start.attributes = std::move(a);
            if (const auto at = m_start.description.find(" - TO DEFINE"); at != std::string::npos) m_start.description.erase(at);
        }
        // LIB-13: a copy of a default model is the company's own part, no longer the generic one.
        if (m_start.attributes.boolean("default_model", false)) {
            core::Json a = core::Json::object();
            for (const auto& [k, v] : m_start.attributes.members())
                if (k != "default_model") a.set(k, v);
            m_start.attributes = std::move(a);
        }
    }
    for (const auto& [k, v] : m_start.attributes.members())
        if (k != "status") m_attributes.set(k, v);
    m_propertiesKind = m_start.kind;
    setWindowTitle(m_editing ? tr("Edit Library Part %1").arg(qs(m_start.key())) : tr("New Library Part"));
    buildUi();
    load(m_start);
}

void PartEditorDialog::buildUi() {
    auto* layout = new QVBoxLayout(this);
    auto* columns = new QHBoxLayout;
    layout->addLayout(columns, 1);

    // Identity.
    auto* left = new QVBoxLayout;
    columns->addLayout(left, 1);
    auto* idBox = new QGroupBox(tr("Part"), this);
    auto* form = new QFormLayout(idBox);
    m_kind = new QComboBox(idBox);
    m_kind->setObjectName("kind");
    for (lib::PartKind k : kKinds) m_kind->addItem(qs(std::string(lib::toString(k))), static_cast<int>(k));
    m_internalPn = new QLineEdit(idBox);
    m_internalPn->setObjectName("internalPn");
    m_internalPn->setPlaceholderText(tr("Free format, e.g. LVD-100234 or the customer's code"));
    m_description = new QLineEdit(idBox);
    m_description->setObjectName("description");
    m_family = new QLineEdit(idBox);
    m_family->setObjectName("family");
    m_manufacturer = new QLineEdit(idBox);
    m_manufacturer->setObjectName("manufacturer");
    m_mpn = new QLineEdit(idBox);
    m_mpn->setObjectName("mpn");
    m_mpn->setPlaceholderText(tr("Optional"));
    m_datasheet = new QLineEdit(idBox);
    m_datasheet->setObjectName("datasheet");
    m_status = new QComboBox(idBox);
    m_status->setObjectName("status");
    m_status->addItem(tr("(none)"), QString());
    for (const char* s : {"preferred", "approved", "nfnd", "not_approved", "restricted", "obsolete"}) m_status->addItem(s, QString(s));
    form->addRow(tr("Kind:"), m_kind);
    form->addRow(tr("Internal P/N:"), m_internalPn);
    form->addRow(tr("Description:"), m_description);
    form->addRow(tr("Family:"), m_family);
    form->addRow(tr("Manufacturer:"), m_manufacturer);
    form->addRow(tr("Manufacturer P/N:"), m_mpn);
    form->addRow(tr("Data sheet:"), m_datasheet);
    form->addRow(tr("Status:"), m_status);
    left->addWidget(idBox);

    auto* altBox = new QGroupBox(tr("Other approved manufacturer P/Ns"), this);
    auto* altLayout = new QVBoxLayout(altBox);
    m_otherMpns = new QTableWidget(0, 2, altBox);
    m_otherMpns->setObjectName("otherMpns");
    m_otherMpns->setHorizontalHeaderLabels({tr("Manufacturer"), tr("Manufacturer P/N")});
    m_otherMpns->horizontalHeader()->setStretchLastSection(true);
    m_otherMpns->verticalHeader()->hide();
    m_otherMpns->setMinimumHeight(90);
    altLayout->addWidget(m_otherMpns);
    auto* altButtons = new QHBoxLayout;
    auto* addAlt = new QPushButton(tr("Add"), altBox);
    auto* removeAlt = new QPushButton(tr("Remove"), altBox);
    altButtons->addWidget(addAlt);
    altButtons->addWidget(removeAlt);
    altButtons->addStretch();
    altLayout->addLayout(altButtons);
    left->addWidget(altBox);
    connect(addAlt, &QPushButton::clicked, this, [this] { m_otherMpns->insertRow(m_otherMpns->rowCount()); });
    connect(removeAlt, &QPushButton::clicked, this, [this] {
        if (m_otherMpns->currentRow() >= 0) m_otherMpns->removeRow(m_otherMpns->currentRow());
    });

    auto* destBox = new QGroupBox(tr("Save to"), this);
    auto* destLayout = new QVBoxLayout(destBox);
    m_destination = new QComboBox(destBox);
    m_destination->setObjectName("destination");
    destLayout->addWidget(m_destination);
    left->addWidget(destBox);
    left->addStretch();

    // Properties of the kind, and the connector definition.
    auto* right = new QVBoxLayout;
    columns->addLayout(right, 2);
    m_propertiesBox = new QGroupBox(tr("Properties"), this);
    m_propertiesBox->setObjectName("properties");
    new QFormLayout(m_propertiesBox);
    right->addWidget(m_propertiesBox);
    m_connectorBox = new QGroupBox(tr("Connector"), this);
    right->addWidget(m_connectorBox, 1);
    auto* conn = new QVBoxLayout(m_connectorBox);
    auto* cform = new QFormLayout;
    m_gender = new QComboBox(m_connectorBox);
    m_gender->setObjectName("gender");
    m_gender->addItem(tr("Pins"), QString("pin"));
    m_gender->addItem(tr("Sockets"), QString("socket"));
    m_shell = new QLineEdit(m_connectorBox);
    m_shell->setObjectName("shell");
    m_faceShape = new QComboBox(m_connectorBox);
    m_faceShape->setObjectName("faceShape");
    m_faceShape->addItem(tr("Rectangular"), QString("rectangular"));
    m_faceShape->addItem(tr("Circular"), QString("circular"));
    m_faceShape->addItem(tr("D-Sub"), QString("dsub"));
    auto spin = [this](const char* name) {
        auto* s = new QDoubleSpinBox(m_connectorBox);
        s->setObjectName(name);
        s->setRange(0, 1000);
        s->setDecimals(2);
        s->setSuffix(" mm");
        return s;
    };
    m_faceWidth = spin("faceWidth");
    m_faceHeight = spin("faceHeight");
    cform->addRow(tr("Contacts:"), m_gender);
    cform->addRow(tr("Shell size:"), m_shell);
    cform->addRow(tr("Face outline:"), m_faceShape);
    cform->addRow(tr("Face width / diameter:"), m_faceWidth);
    cform->addRow(tr("Face height:"), m_faceHeight);
    conn->addLayout(cform);
    auto* cavLabel = new QLabel(tr("Cavities (mating face, mm; origin at the centre, key up):"), m_connectorBox);
    conn->addWidget(cavLabel);
    m_cavities = new QTableWidget(0, 6, m_connectorBox);
    m_cavities->setObjectName("cavities");
    m_cavities->setHorizontalHeaderLabels({tr("Name"), tr("X"), tr("Y"), tr("Contact size"), tr("AWG min"), tr("AWG max")});
    m_cavities->verticalHeader()->hide();
    m_cavities->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    conn->addWidget(m_cavities, 1);
    auto* cavButtons = new QHBoxLayout;
    auto* addCav = new QPushButton(tr("Add"), m_connectorBox);
    auto* removeCav = new QPushButton(tr("Remove"), m_connectorBox);
    auto* grid = new QPushButton(tr("Grid..."), m_connectorBox);
    grid->setToolTip(tr("Replace the cavities with rows and columns at a pitch"));
    cavButtons->addWidget(addCav);
    cavButtons->addWidget(removeCav);
    cavButtons->addWidget(grid);
    cavButtons->addStretch();
    conn->addLayout(cavButtons);
    m_keepBody = new QCheckBox(m_connectorBox);
    m_keepBody->setObjectName("keepBody");
    conn->addWidget(m_keepBody);
    m_face = new FaceView(m_connectorBox);
    m_face->setMinimumSize(240, 150);
    conn->addWidget(m_face, 1);
    connect(addCav, &QPushButton::clicked, this, [this] {
        lib::Cavity c;
        c.name = std::to_string(m_cavities->rowCount() + 1);
        addCavityRow(c);
        refreshPreview();
    });
    connect(removeCav, &QPushButton::clicked, this, [this] {
        if (m_cavities->currentRow() >= 0) m_cavities->removeRow(m_cavities->currentRow());
        refreshPreview();
    });
    connect(grid, &QPushButton::clicked, this, &PartEditorDialog::gridDialog);
    connect(m_cavities, &QTableWidget::itemChanged, this, &PartEditorDialog::refreshPreview);
    connect(m_gender, &QComboBox::currentIndexChanged, this, &PartEditorDialog::refreshPreview);
    connect(m_faceShape, &QComboBox::currentIndexChanged, this, &PartEditorDialog::refreshPreview);
    connect(m_faceWidth, &QDoubleSpinBox::valueChanged, this, &PartEditorDialog::refreshPreview);
    connect(m_faceHeight, &QDoubleSpinBox::valueChanged, this, &PartEditorDialog::refreshPreview);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &PartEditorDialog::kindChanged);

    m_message = new QLabel(this);
    m_message->setObjectName("message");
    m_message->setWordWrap(true);
    layout->addWidget(m_message);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (save()) accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(1000, 640);
}

void PartEditorDialog::load(const lib::Part& p) {
    m_kind->setCurrentIndex(std::max(0, m_kind->findData(static_cast<int>(p.kind))));
    m_kind->setEnabled(!m_editing);
    m_internalPn->setText(qs(p.internalPn));
    m_description->setText(qs(p.description));
    m_family->setText(qs(p.family));
    m_manufacturer->setText(qs(p.manufacturer));
    m_mpn->setText(qs(p.mpn));
    m_datasheet->setText(qs(p.datasheet));
    m_status->setCurrentIndex(std::max(0, m_status->findData(qs(p.attributes.str("status")))));
    for (const lib::ManufacturerPn& m : p.otherMpns) {
        const int r = m_otherMpns->rowCount();
        m_otherMpns->insertRow(r);
        m_otherMpns->setItem(r, 0, new QTableWidgetItem(qs(m.manufacturer)));
        m_otherMpns->setItem(r, 1, new QTableWidgetItem(qs(m.mpn)));
    }
    const QSignalBlocker block(m_cavities);
    if (p.connector) {
        const lib::ConnectorDef& d = *p.connector;
        m_gender->setCurrentIndex(d.gender == "socket" ? 1 : 0);
        m_shell->setText(qs(d.shell));
        m_faceShape->setCurrentIndex(std::max(0, m_faceShape->findData(qs(d.face.shape))));
        m_faceWidth->setValue(d.face.width);
        m_faceHeight->setValue(d.face.height);
        for (const lib::Cavity& c : d.cavities) addCavityRow(c);
        m_keepBody->setText(tr("Keep the 3D body of the template (%n solid(s))", nullptr, static_cast<int>(d.body.size())));
        m_keepBody->setChecked(!d.body.empty());
        m_keepBody->setVisible(!d.body.empty());
    } else {
        m_keepBody->setVisible(false);
    }

    // Where it goes: back to its file when editing; otherwise the company library or the project's own.
    if (m_editing) {
        m_destination->addItem(tr("Its file: %1").arg(qs(m_start.source)));
        m_destination->setItemData(0, qs(m_start.source), kRoleFile);
        m_destination->setEnabled(false);
    } else {
        const std::filesystem::path company = m_session.companyLibraryDir();
        std::error_code ec;
        if (!company.empty() && std::filesystem::is_directory(company, ec)) {
            m_destination->addItem(tr("Company library (shared): %1").arg(QString::fromStdWString(company.wstring())));
            m_destination->setItemData(m_destination->count() - 1, QString::fromStdWString(company.wstring()), kRoleDir);
        }
        if (m_session.hasProject()) {
            m_destination->addItem(tr("Project library (custom parts of this project)"));
            m_destination->setItemData(m_destination->count() - 1, QString(), kRoleDir);
        }
        if (m_destination->count() == 0)
            m_message->setText(tr("No library to save to: choose the company library folder (Library menu) or open a project."));
    }
    kindChanged();
}

void PartEditorDialog::addCavityRow(const lib::Cavity& c) {
    const int r = m_cavities->rowCount();
    m_cavities->insertRow(r);
    m_cavities->setItem(r, Name, new QTableWidgetItem(qs(c.name)));
    m_cavities->setItem(r, X, new QTableWidgetItem(numberText(c.x)));
    m_cavities->setItem(r, Y, new QTableWidgetItem(numberText(c.y)));
    m_cavities->setItem(r, Size, new QTableWidgetItem(qs(c.contactSize)));
    m_cavities->setItem(r, AwgMin, new QTableWidgetItem(c.awgMin > 0 || c.awgMax > 0 ? numberText(c.awgMin) : QString()));
    m_cavities->setItem(r, AwgMax, new QTableWidgetItem(c.awgMin > 0 || c.awgMax > 0 ? numberText(c.awgMax) : QString()));
}

void PartEditorDialog::fillGrid(int rows, int columns, double pitch, bool letters) {
    {
        const QSignalBlocker block(m_cavities);
        m_cavities->setRowCount(0);
        const double mirror = m_gender->currentData().toString() == "socket" ? -1 : 1;
        for (int r = 1; r <= rows; ++r)
            for (int c = 1; c <= columns; ++c) {
                lib::Cavity k;
                k.name = letters ? std::string(1, static_cast<char>('A' + (r - 1) % 26)) + std::to_string(c) : std::to_string((r - 1) * columns + c);
                k.x = std::round((c - (columns + 1) / 2.0) * pitch * mirror * 1000) / 1000 + 0.0;
                k.y = std::round(((rows + 1) / 2.0 - r) * pitch * 1000) / 1000 + 0.0;
                addCavityRow(k);
            }
    }
    // A new grid: the face fits it, and a template body (sized for the old one) gives way to the box from the face.
    m_faceWidth->setValue(columns * pitch + 4);
    m_faceHeight->setValue(rows * pitch + 4);
    m_keepBody->setChecked(false);
    refreshPreview();
}

void PartEditorDialog::gridDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Cavity Grid"));
    auto* form = new QFormLayout(&dlg);
    auto* rows = new QSpinBox(&dlg);
    rows->setRange(1, 26);
    rows->setValue(2);
    auto* cols = new QSpinBox(&dlg);
    cols->setRange(1, 100);
    cols->setValue(8);
    auto* pitch = new QDoubleSpinBox(&dlg);
    pitch->setRange(0.1, 50);
    pitch->setDecimals(2);
    pitch->setValue(2.54);
    pitch->setSuffix(" mm");
    auto* names = new QComboBox(&dlg);
    names->addItem(tr("1, 2, 3 ..."));
    names->addItem(tr("A1, A2 ... B1, B2 ..."));
    form->addRow(tr("Rows:"), rows);
    form->addRow(tr("Ways per row:"), cols);
    form->addRow(tr("Pitch:"), pitch);
    form->addRow(tr("Names:"), names);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);
    if (dlg.exec() == QDialog::Accepted) fillGrid(rows->value(), cols->value(), pitch->value(), names->currentIndex() == 1);
}

void PartEditorDialog::kindChanged() {
    const auto kind = static_cast<lib::PartKind>(m_kind->currentData().toInt());
    (void)readProperties(m_attributes);  // keep what was typed for the previous kind
    m_propertiesKind = kind;
    buildProperties();
    m_connectorBox->setVisible(kind == lib::PartKind::Connector);
    m_propertiesBox->setVisible(!m_fields.empty());
    refreshPreview();
}

void PartEditorDialog::buildProperties() {
    auto* form = static_cast<QFormLayout*>(m_propertiesBox->layout());
    while (form->rowCount() > 0) form->removeRow(0);
    m_fields.clear();
    for (const FieldDef& d : fieldsOf(m_propertiesKind)) {
        Field f{d.key, d.type, tr(d.label), nullptr, nullptr, false};
        const core::Json* v = m_attributes.find(d.key);
        if (v) {
            const bool shown = d.type == Bool        ? v->isBool()
                               : d.type == AwgRange  ? v->isArray() && v->items().size() == 2
                               : d.type == TextList  ? v->isArray()
                               : d.type == Text || d.type == Gender ? v->isString()
                                                                     : v->isNumber();
            f.keep = !shown;
        }
        const QString name = QString("attr_") + d.key;
        switch (d.type) {
            case Bool: {
                auto* c = new QCheckBox(f.label, m_propertiesBox);
                c->setChecked(v && v->boolean(false));
                f.widget = c;
                form->addRow(QString(), c);
                break;
            }
            case Gender: {
                auto* c = new QComboBox(m_propertiesBox);
                c->addItem(tr("(not given)"), QString());
                c->addItem(tr("Pin"), QString("pin"));
                c->addItem(tr("Socket"), QString("socket"));
                c->setCurrentIndex(std::max(0, c->findData(v && v->isString() ? qs(v->str()) : QString())));
                f.widget = c;
                form->addRow(f.label, c);
                break;
            }
            case AwgRange: {
                auto* lo = new QLineEdit(m_propertiesBox);
                auto* hi = new QLineEdit(m_propertiesBox);
                lo->setPlaceholderText(tr("from"));
                hi->setPlaceholderText(tr("to"));
                if (v && v->isArray() && v->items().size() == 2) {
                    lo->setText(awgText(v->items()[0].num()));
                    hi->setText(awgText(v->items()[1].num()));
                }
                hi->setObjectName(name + "_max");
                auto* row = new QWidget(m_propertiesBox);
                auto* h = new QHBoxLayout(row);
                h->setContentsMargins(0, 0, 0, 0);
                h->addWidget(lo);
                h->addWidget(new QLabel(QString::fromUtf8("–"), row));
                h->addWidget(hi);
                f.widget = lo;
                f.second = hi;
                form->addRow(f.label, row);
                break;
            }
            default: {
                auto* e = new QLineEdit(m_propertiesBox);
                if (v) {
                    if (d.type == TextList && v->isArray()) {
                        QStringList items;
                        for (const core::Json& x : v->items()) items << (x.isString() ? qs(x.str()) : QString());
                        e->setText(items.join(", "));
                    } else if (v->isString()) {
                        e->setText(qs(v->str()));
                    } else if (v->isNumber()) {
                        e->setText(d.type == Awg ? awgText(v->num()) : numberText(v->num()));
                    }
                }
                if (d.type == Awg) e->setPlaceholderText(tr("e.g. 22 or 1/0"));
                f.widget = e;
                form->addRow(f.label, e);
                break;
            }
        }
        f.widget->setObjectName(name);
        m_fields.push_back(std::move(f));
    }
}

QString PartEditorDialog::readProperties(core::Json& attributes) const {
    QString error;
    auto fail = [&](const Field& f, const QString& what) {
        if (error.isEmpty()) error = QString(f.label).remove(':') + ": " + what;
    };
    for (const Field& f : m_fields) {
        std::optional<core::Json> value;
        if (f.type == Bool) {
            value = core::Json(static_cast<QCheckBox*>(f.widget)->isChecked());
        } else if (f.type == Gender) {
            const QString g = static_cast<QComboBox*>(f.widget)->currentData().toString();
            if (!g.isEmpty()) value = core::Json(g.toStdString());
        } else if (f.type == AwgRange) {
            const QString a = static_cast<QLineEdit*>(f.widget)->text().trimmed();
            const QString b = static_cast<QLineEdit*>(f.second)->text().trimmed();
            if (!a.isEmpty() || !b.isEmpty()) {
                const auto x = awgValue(a.isEmpty() ? b : a), y = awgValue(b.isEmpty() ? a : b);
                if (!x || !y || *x < 0 || *y < 0) {
                    fail(f, tr("expected two gauges between 0 and 60 AWG"));
                } else {
                    core::Json r = core::Json::array();
                    r.push(std::min(*x, *y));
                    r.push(std::max(*x, *y));
                    value = std::move(r);
                }
            }
        } else {
            const QString t = static_cast<QLineEdit*>(f.widget)->text().trimmed();
            if (!t.isEmpty()) {
                if (f.type == Text) {
                    value = core::Json(t.toStdString());
                } else if (f.type == TextList) {
                    core::Json list = core::Json::array();
                    for (const QString& s : t.split(',')) list.push(s.trimmed().toStdString());
                    value = std::move(list);
                } else if (f.type == Awg) {
                    if (const auto a = awgValue(t)) value = core::Json(*a);
                    else fail(f, tr("not a gauge (e.g. 22 or 1/0)"));
                } else {
                    const auto n = number(t);
                    if (!n || *n < 0 || (f.type == Integer && std::fabs(*n - std::round(*n)) > 1e-9)) fail(f, tr("not a valid number"));
                    else value = core::Json(*n);
                }
            }
        }
        if (!value && f.keep) continue;  // e.g. a contact's AWG range while the kind shows a wire
        put(attributes, f.key, std::move(value));
    }
    return error;
}

lib::Part PartEditorDialog::currentPart() const {
    lib::Part p = m_start;
    p.kind = static_cast<lib::PartKind>(m_kind->currentData().toInt());
    p.internalPn = str(m_internalPn->text());
    p.description = str(m_description->text());
    p.family = str(m_family->text());
    p.manufacturer = str(m_manufacturer->text());
    p.mpn = str(m_mpn->text());
    p.datasheet = str(m_datasheet->text());
    core::Json attributes = m_attributes;
    (void)readProperties(attributes);
    if (const QString s = m_status->currentData().toString(); !s.isEmpty()) attributes.set("status", s.toStdString());
    p.attributes = std::move(attributes);
    p.otherMpns.clear();
    for (int r = 0; r < m_otherMpns->rowCount(); ++r) {
        const QTableWidgetItem* m = m_otherMpns->item(r, 0);
        const QTableWidgetItem* n = m_otherMpns->item(r, 1);
        lib::ManufacturerPn x{m ? str(m->text()) : std::string(), n ? str(n->text()) : std::string()};
        if (!x.mpn.empty() || !x.manufacturer.empty()) p.otherMpns.push_back(std::move(x));
    }
    if (p.kind != lib::PartKind::Connector) {
        p.connector.reset();
        return p;
    }
    lib::ConnectorDef d;
    d.gender = m_gender->currentData().toString().toStdString();
    d.shell = str(m_shell->text());
    d.face.shape = m_faceShape->currentData().toString().toStdString();
    d.face.width = m_faceWidth->value();
    d.face.height = m_faceHeight->value();
    auto text = [this](int r, int c) { return m_cavities->item(r, c) ? m_cavities->item(r, c)->text() : QString(); };
    for (int r = 0; r < m_cavities->rowCount(); ++r) {
        lib::Cavity c;
        c.name = str(text(r, Name));
        c.x = number(text(r, X)).value_or(std::nan(""));
        c.y = number(text(r, Y)).value_or(std::nan(""));
        c.contactSize = str(text(r, Size));
        const auto a0 = number(text(r, AwgMin)), a1 = number(text(r, AwgMax));
        if (a0 || a1) {
            c.awgMin = std::min(a0.value_or(*a1), a1.value_or(*a0));
            c.awgMax = std::max(a0.value_or(*a1), a1.value_or(*a0));
        }
        d.cavities.push_back(std::move(c));
    }
    if (m_start.connector && m_keepBody->isChecked()) d.body = m_start.connector->body;
    p.connector = std::move(d);
    return p;
}

void PartEditorDialog::refreshPreview() {
    const lib::Part p = currentPart();
    std::optional<lib::ConnectorDef> d = p.connector;
    if (d)  // only the cavities with valid coordinates
        std::erase_if(d->cavities, [](const lib::Cavity& c) { return !std::isfinite(c.x) || !std::isfinite(c.y); });
    m_face->setConnector(d);
}

QString PartEditorDialog::status() const {
    return m_message->text();
}

bool PartEditorDialog::save() {
    const lib::Part p = currentPart();
    auto fail = [this](const QString& text) {
        m_message->setText(text);
        return false;
    };
    if (p.internalPn.empty()) return fail(tr("Give the part its internal part number."));
    {
        core::Json scratch = m_attributes;
        if (const QString e = readProperties(scratch); !e.isEmpty()) return fail(e);
    }
    if (p.connector)
        for (const lib::Cavity& c : p.connector->cavities)
            if (!std::isfinite(c.x) || !std::isfinite(c.y)) return fail(tr("Cavity %1: X and Y must be numbers.").arg(qs(c.name)));
    // The internal part number must not name another part of the library (or a part a generator makes).
    if (auto other = m_session.library().find(p.internalPn); other) {
        const bool same = m_editing && other->key() == m_start.key() && other->source == m_start.source;
        if (!same)
            return fail(tr("%1 is already a part of the library (%2, %3).")
                            .arg(qs(p.internalPn), qs(std::string(lib::toString(other->layer))), qs(other->source.empty() ? other->generator : other->source)));
    }
    if (m_destination->count() == 0) return fail(tr("No library to save to: choose the company library folder (Library menu) or open a project."));
    std::filesystem::path dir, file;
    if (m_editing) {
        file = std::filesystem::path(m_destination->itemData(0, kRoleFile).toString().toStdWString());
        dir = file.parent_path();
    } else {
        const QString d = m_destination->currentData(kRoleDir).toString();
        if (d.isEmpty()) {
            auto pd = m_session.projectLibraryDir();
            if (!pd) return fail(qs(pd.error().message));
            dir = *pd;
        } else {
            dir = std::filesystem::path(d.toStdWString());
        }
    }
    auto written = lib::savePart(dir, p, file, m_editing ? m_start.key() : std::string());
    if (!written) return fail(qs(written.error().message));
    m_savedKey = qs(p.internalPn);
    m_session.reloadLibrary();
    m_message->setText(tr("Saved to %1.").arg(QString::fromStdWString(written->wstring())));
    return true;
}

}  // namespace lvd::app
