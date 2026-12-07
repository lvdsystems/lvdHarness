// SPDX-License-Identifier: Apache-2.0
#include "app/table_models.h"

#include <QBrush>
#include <QColor>
#include <QLocale>

#include <algorithm>
#include <cmath>
#include <set>

#include "app/color_picker.h"
#include "app/session.h"
#include "app/units.h"
#include "app/wire_colors.h"
#include "checks/checks.h"
#include "core/naming.h"
#include "core/ops.h"
#include "lib/library.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}
std::string ss(const QVariant& v) {
    return v.toString().trimmed().toStdString();
}

// AWG text: 22, 1/0 (= 0) ... 4/0 (= -3). `c` gives the locale-invariant value used between delegate and model.
QString awgText(double v, bool c = false) {
    const double r = std::round(v);
    if (std::fabs(v - r) < 1e-9 && r <= 0) return QString("%1/0").arg(static_cast<int>(1 - r));
    return (c ? QLocale::c() : QLocale()).toString(v, 'g', 4);
}

// Gauges offered for a wire chosen by gauge only (NET-05).
constexpr double kUsualGauges[] = {30, 28, 26, 24, 22, 20, 18, 16, 14, 12, 10, 8, 6, 4, 2, 1, 0, -1, -2, -3};

bool anyOf(const std::vector<core::Change>& changes, core::EntityKind kind, bool& structural) {
    bool hit = false;
    for (const core::Change& c : changes)
        if (c.kind == kind) {
            hit = true;
            if (c.type != core::ChangeType::Modified) structural = true;
        }
    return hit;
}

}  // namespace

// ---- base ----------------------------------------------------------------------------------------------------

HarnessTableModel::HarnessTableModel(Session& session, QObject* parent)
    : QAbstractTableModel(parent), m_session(session) {
    auto reset = [this] {
        beginResetModel();
        endResetModel();
    };
    connect(&session, &Session::currentChanged, this, reset);
    connect(&session, &Session::sessionChanged, this, reset);
    connect(&session, &Session::libraryReloaded, this, [this] {
        if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    });
    connect(&session, &Session::projectChanged, this, [this] {  // PRJ-10: display units changed
        emit headerDataChanged(Qt::Horizontal, 0, columnCount() - 1);
        if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    });
    connect(&session, &Session::harnessChanged, this, [this, reset](const std::vector<core::Change>& changes) {
        bool structural = false;
        if (!affectedBy(changes, structural)) return;
        if (structural) {
            reset();
        } else if (rowCount() > 0) {
            emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
        }
    });
}

const core::Harness* HarnessTableModel::harness() const {
    core::HarnessDocument* d = m_session.current();
    return d ? &d->harness() : nullptr;
}

int HarnessTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    const core::Harness* h = harness();
    return h ? count(*h) : 0;
}

int HarnessTableModel::rowOf(const core::Id& id) const {
    for (int r = 0; r < rowCount(); ++r)
        if (idAt(r) == id) return r;
    return -1;
}

// ---- wires ---------------------------------------------------------------------------------------------------

WireTableModel::WireTableModel(Session& session, QObject* parent) : HarnessTableModel(session, parent) {}

int WireTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

core::Id WireTableModel::idAt(int row) const {
    const core::Harness* h = harness();
    if (!h || row < 0 || row >= static_cast<int>(h->wires.size())) return {};
    return h->wires[static_cast<std::size_t>(row)].id;
}

bool WireTableModel::affectedBy(const std::vector<core::Change>& changes, bool& structural) const {
    // Endpoint texts show connector, splice and terminal names; the cable column shows cable names.
    bool hit = anyOf(changes, core::EntityKind::Wire, structural);
    bool ignore = false;
    for (core::EntityKind k : {core::EntityKind::Connector, core::EntityKind::Splice, core::EntityKind::Terminal,
                               core::EntityKind::Cable})
        hit = anyOf(changes, k, ignore) || hit;
    return hit;
}

QVariant WireTableModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return QAbstractTableModel::headerData(section, o, role);
    switch (section) {
        case Name: return tr("Wire");
        case From: return tr("From");
        case To: return tr("To");
        case Part: return tr("Part number");
        case Awg: return DisplayUnits::of(m_session).mm2 ? tr("Size (mm²)") : tr("AWG");
        case Color: return tr("Colour");
        case Length: return tr("Length (%1)").arg(DisplayUnits::of(m_session).lengthUnit());
        case Signal: return tr("Signal");
        case Cable: return tr("Cable");
        case Notes: return tr("Notes");
        default: return {};
    }
}

Qt::ItemFlags WireTableModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (!index.isValid() || index.column() == Cable) return f;
    if (index.column() == Awg) {  // a core without its own part takes the cable's gauge
        const core::Harness* h = harness();
        if (h && index.row() < static_cast<int>(h->wires.size())) {
            const core::Wire& w = h->wires[static_cast<std::size_t>(index.row())];
            if (w.part.empty() && !w.cable.empty()) return f;
        }
    }
    return f | Qt::ItemIsEditable;
}

QVariant WireTableModel::data(const QModelIndex& index, int role) const {
    const core::Harness* h = harness();
    if (!h || !index.isValid() || index.row() >= static_cast<int>(h->wires.size())) return {};
    const core::Wire& w = h->wires[static_cast<std::size_t>(index.row())];
    if (role == Qt::DisplayRole || role == Qt::EditRole) {
        switch (index.column()) {
            case Name: return qs(w.name);
            case From: return qs(core::endpointText(*h, w.from));
            case To: return qs(core::endpointText(*h, w.to));
            case Part: {
                if (!w.part.empty() || w.cable.empty()) return qs(w.part.mpn);
                const core::Cable* c = core::findById(h->cables, w.cable);
                return role == Qt::DisplayRole && c ? qs(c->part.mpn) : QString();
            }
            case Awg: {
                const auto awg = checks::wireAwg(*h, w, m_session.library());
                if (!awg) return QVariant();
                // The gauge picker works in AWG; with mm² shown, the cell shows the cross-section of that gauge.
                if (role == Qt::DisplayRole && DisplayUnits::of(m_session).mm2) return DisplayUnits::of(m_session).gauge(*awg);
                return awgText(*awg, role == Qt::EditRole);
            }
            case Color: return qs(w.color);
            case Length: {
                const DisplayUnits u = DisplayUnits::of(m_session);
                return role == Qt::EditRole ? u.length(w.length) : (w.length > 0 ? u.length(w.length) : QString());
            }
            case Signal: return qs(w.signal);
            case Cable: {
                const core::Cable* c = core::findById(h->cables, w.cable);
                return c ? qs(c->name) : QString();
            }
            case Notes: return qs(w.notes);
            default: return {};
        }
    }
    if (role == Qt::DecorationRole && index.column() == Color && !w.color.empty()) {
        const WireColors c = wireColors(qs(w.color), QColor());
        if (c.base.isValid()) return colorIcon(qs(w.color));  // base with the stripe on the right half
    }
    if (role == Qt::ToolTipRole && index.column() == Color)
        return tr("Double-click or F2 for the colour list, or type a code: WH/BU, wh-bu, 9/6.");
    if (index.column() == Awg && role == GaugeChoicesRole) {
        QVariantList out;
        // PRJ-10: with mm² shown, each gauge also gives its cross-section.
        const DisplayUnits u = DisplayUnits::of(m_session);
        auto size = [&](double g) { return u.mm2 ? tr("%1 mm² (%2 AWG)").arg(u.gauge(g), awgText(g)) : tr("%1 AWG").arg(awgText(g)); };
        const auto variants = lib::gaugeVariants(m_session.library(), w.part);
        for (const lib::GaugeVariant& v : variants)
            out << QVariantMap{{"text", size(v.awg) + "  " + qs(v.part.mpn)}, {"value", awgText(v.awg, true)}};
        if (variants.empty() && w.part.empty()) {
            out << QVariantMap{{"text", tr("(none)")}, {"value", QString()}};
            for (double g : kUsualGauges) out << QVariantMap{{"text", size(g)}, {"value", awgText(g, true)}};
        }
        return out;
    }
    if (role == Qt::ToolTipRole && index.column() == Awg) {
        if (w.part.empty() && !w.cable.empty()) return tr("A cable core takes the gauge of the cable part.");
        if (w.part.empty())
            return tr("Choose a gauge now and the part later: the gauge is kept until a part is chosen.");
        return tr("Choosing another gauge changes the part number within the same family and colour.");
    }
    if (role == Qt::ForegroundRole && index.column() == Awg && w.part.empty() && w.cable.empty() && w.gauge)
        return QBrush(QColor(0x1f, 0x6f, 0xeb));  // gauge only: no part yet
    if (role == Qt::ForegroundRole && index.column() == Part && w.part.empty() && !w.cable.empty())
        return QBrush(QColor(0x80, 0x80, 0x80));  // inherited from the cable
    if (role == Qt::TextAlignmentRole && (index.column() == Length || index.column() == Awg))
        return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::ToolTipRole && (index.column() == From || index.column() == To))
        return tr("Type P1.3 for cavity 3 of P1, SP1 for a splice, T1 for a terminal, or leave empty for an open end.");
    return {};
}

bool WireTableModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || role != Qt::EditRole || !index.isValid()) return false;
    const core::Harness& h = doc->harness();
    if (index.row() >= static_cast<int>(h.wires.size())) return false;
    core::Wire w = h.wires[static_cast<std::size_t>(index.row())];
    const std::string text = ss(value);
    switch (index.column()) {
        case Name:
            if (text.empty()) {
                emit editRejected(tr("A wire needs a name."));
                return false;
            }
            w.name = text;
            break;
        case From:
        case To: {
            auto e = core::parseEndpoint(h, text);
            if (!e) {
                emit editRejected(qs(e.error().message));
                return false;
            }
            (index.column() == From ? w.from : w.to) = *e;
            break;
        }
        case Part: {
            if (text.empty()) {
                w.part = {};
                break;
            }
            auto p = m_session.library().find(text);
            if (p && p->kind != lib::PartKind::Wire && p->kind != lib::PartKind::Cable) {
                emit editRejected(tr("%1 is a %2, not a wire.").arg(qs(text), qs(std::string(lib::toString(p->kind)))));
                return false;
            }
            w.part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, text});
            // Take the colour from the part when the wire has none yet.
            if (p && w.color.empty()) w.color = p->attributes.str("color");
            // A gauge chosen first is done with once the part has it (otherwise CHK-02 reports the difference).
            if (w.gauge && p)
                if (const core::Json* a = p->attributes.find("awg"); a && a->isNumber() && std::fabs(a->num() - *w.gauge) < 1e-9)
                    w.gauge.reset();
            break;
        }
        case Awg: {
            if (w.part.empty() && !w.cable.empty()) return false;
            if (text.empty()) {
                w.gauge.reset();
                break;
            }
            // AWG from the gauge picker; a cross-section typed or pasted as "0.5 mm2" (or a number with mm² shown)
            // takes the nearest gauge (PRJ-10).
            const DisplayUnits u = DisplayUnits::of(m_session);
            const QString typed = value.toString();
            std::optional<double> awg;
            if (typed.contains("mm", Qt::CaseInsensitive)) {
                awg = DisplayUnits{false, true}.parseGauge(typed);  // "0.5 mm2": a cross-section
            } else {
                awg = lib::parseAwg(text);  // the gauge picker and AWG text
                if (u.mm2 && (!awg || std::fabs(*awg - std::round(*awg)) > 1e-9)) awg = u.parseGauge(typed);  // "0,5"
            }
            if (!awg) {
                emit editRejected(u.mm2 ? tr("Enter a cross-section in mm² (0.5) or a gauge in AWG (22 AWG, 1/0).")
                                        : tr("Enter a gauge in AWG: 22, 1/0..."));
                return false;
            }
            if (w.part.empty()) {
                w.gauge = *awg;
                break;
            }
            const auto variants = lib::gaugeVariants(m_session.library(), w.part);
            const auto v = std::find_if(variants.begin(), variants.end(),
                                        [&](const lib::GaugeVariant& x) { return std::fabs(x.awg - *awg) < 1e-9; });
            if (v == variants.end()) {
                emit editRejected(variants.empty()
                                      ? tr("The gauge comes from part %1: change the part number.").arg(qs(w.part.mpn))
                                      : tr("%1 AWG is not available in the family of %2.").arg(awgText(*awg), qs(w.part.mpn)));
                return false;
            }
            w.part = v->part;
            w.gauge.reset();
            break;
        }
        case Color: w.color = normalizeColorCode(QString::fromStdString(text)).toStdString(); break;
        case Length: {
            const DisplayUnits u = DisplayUnits::of(m_session);
            const auto v = u.parseLength(value.toString());
            if (!v) {
                emit editRejected(u.inches ? tr("Enter a length in inches (or with \"mm\").") : tr("Enter a length in millimetres."));
                return false;
            }
            w.length = std::round(*v * 1000.0) / 1000.0;  // files keep mm
            break;
        }
        case Signal: w.signal = text; break;
        case Notes: w.notes = value.toString().toStdString(); break;
        default: return false;
    }
    if (w == h.wires[static_cast<std::size_t>(index.row())]) return true;
    if (auto r = core::ops::updateWire(*doc, w); !r) {
        emit editRejected(qs(r.error().message));
        return false;
    }
    return true;
}

// ---- connectors ----------------------------------------------------------------------------------------------

ConnectorTableModel::ConnectorTableModel(Session& session, QObject* parent) : HarnessTableModel(session, parent) {}

int ConnectorTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

core::Id ConnectorTableModel::idAt(int row) const {
    const core::Harness* h = harness();
    if (!h || row < 0 || row >= static_cast<int>(h->connectors.size())) return {};
    return h->connectors[static_cast<std::size_t>(row)].id;
}

bool ConnectorTableModel::affectedBy(const std::vector<core::Change>& changes, bool& structural) const {
    bool ignore = false;
    const bool hit = anyOf(changes, core::EntityKind::Connector, structural);
    return anyOf(changes, core::EntityKind::Wire, ignore) || hit;  // wired cavity counts
}

QVariant ConnectorTableModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return QAbstractTableModel::headerData(section, o, role);
    switch (section) {
        case Refdes: return tr("Ref.");
        case Part: return tr("Part number");
        case Description: return tr("Description");
        case Wired: return tr("Wired / cavities");
        case Mate: return tr("Mates with");
        case Notes: return tr("Notes");
        default: return {};
    }
}

Qt::ItemFlags ConnectorTableModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (index.isValid() && (index.column() == Refdes || index.column() == Part || index.column() == Notes))
        f |= Qt::ItemIsEditable;
    return f;
}

QVariant ConnectorTableModel::data(const QModelIndex& index, int role) const {
    const core::Harness* h = harness();
    if (!h || !index.isValid() || index.row() >= static_cast<int>(h->connectors.size())) return {};
    const core::Connector& c = h->connectors[static_cast<std::size_t>(index.row())];
    if (role != Qt::DisplayRole && role != Qt::EditRole) return {};
    switch (index.column()) {
        case Refdes: return qs(c.refdes);
        case Part: return qs(c.part.mpn);
        case Description: {
            if (c.part.empty()) return {};
            auto p = m_session.library().resolve(c.part);
            return p ? qs(p->description) : tr("(not in the library)");
        }
        case Wired: {
            std::set<std::string> used;
            for (const core::Wire& w : h->wires)
                for (const core::Endpoint* e : {&w.from, &w.to})
                    if (e->kind == core::Endpoint::Kind::Cavity && e->target == c.id) used.insert(e->cavity);
            auto p = c.part.empty() ? core::Result<lib::Part>(std::unexpected(core::Error{})) : m_session.library().resolve(c.part);
            if (p && p->connector) return QString("%1 / %2").arg(used.size()).arg(p->connector->cavities.size());
            return QString::number(used.size());
        }
        case Mate: {
            if (c.mate.empty()) return {};
            if (const core::Project* p = m_session.project())
                for (const core::Unit& u : p->units)
                    if (const core::UnitConnector* uc = core::findById(u.connectors, c.mate.connector))
                        return qs(u.refdes + "." + uc->refdes);
            return tr("(missing)");
        }
        case Notes: return qs(c.notes);
        default: return {};
    }
}

bool ConnectorTableModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || role != Qt::EditRole || !index.isValid()) return false;
    const core::Harness& h = doc->harness();
    if (index.row() >= static_cast<int>(h.connectors.size())) return false;
    core::Connector c = h.connectors[static_cast<std::size_t>(index.row())];
    const std::string text = ss(value);
    switch (index.column()) {
        case Refdes:
            if (text.empty() || text.find('.') != std::string::npos) {
                emit editRejected(tr("A reference designator cannot be empty or contain '.'."));
                return false;
            }
            c.refdes = text;
            break;
        case Part: {
            if (text.empty()) {
                c.part = {};
                break;
            }
            auto p = m_session.library().find(text);
            if (p && p->kind != lib::PartKind::Connector) {
                emit editRejected(tr("%1 is not a connector.").arg(qs(text)));
                return false;
            }
            c.part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, text});
            break;
        }
        case Notes: c.notes = value.toString().toStdString(); break;
        default: return false;
    }
    if (c == h.connectors[static_cast<std::size_t>(index.row())]) return true;
    if (auto r = core::ops::updateConnector(*doc, c); !r) {
        emit editRejected(qs(r.error().message));
        return false;
    }
    return true;
}

}  // namespace lvd::app
