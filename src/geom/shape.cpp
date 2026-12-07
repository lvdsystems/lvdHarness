// SPDX-License-Identifier: Apache-2.0
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>

#include "geom/occt_access.h"
#include "geom/shape_data.h"
#include "infra/log.h"

#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_Printer.hxx>
#include <Message_PrinterOStream.hxx>
#include <TCollection_AsciiString.hxx>

#include <mutex>

namespace lvd::geom {

namespace {
class LogPrinter : public Message_Printer {
protected:
    void send(const TCollection_AsciiString& text, const Message_Gravity gravity) const override {
        std::string line = text.ToCString();
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty()) return;
        if (gravity >= Message_Alarm) LVD_LOG_WARN("geom", "occt: {}", line);
        else LVD_LOG_DEBUG("geom", "occt: {}", line);
    }
};
}  // namespace

void ensureKernelLogging() {
    static std::once_flag once;
    std::call_once(once, [] {
        const auto& messenger = Message::DefaultMessenger();
        messenger->RemovePrinters(STANDARD_TYPE(Message_PrinterOStream));
        messenger->AddPrinter(new LogPrinter);
    });
}

const ShapeData* shapeData(const Shape& s) { return s.m_data.get(); }

Shape makeShape(std::shared_ptr<const ShapeData> d) {
    Shape s;
    s.m_data = std::move(d);
    return s;
}

ShapeKind Shape::kind() const {
    if (!m_data) return ShapeKind::Null;
    switch (m_data->shape.ShapeType()) {
        case TopAbs_COMPOUND: return ShapeKind::Compound;
        case TopAbs_COMPSOLID: return ShapeKind::CompSolid;
        case TopAbs_SOLID: return ShapeKind::Solid;
        case TopAbs_SHELL: return ShapeKind::Shell;
        case TopAbs_FACE: return ShapeKind::Face;
        case TopAbs_WIRE: return ShapeKind::Wire;
        case TopAbs_EDGE: return ShapeKind::Edge;
        case TopAbs_VERTEX: return ShapeKind::Vertex;
        default: return ShapeKind::Null;
    }
}

std::size_t Shape::faceCount() const { return m_data ? static_cast<std::size_t>(m_data->faces.Extent()) : 0; }
std::size_t Shape::edgeCount() const { return m_data ? static_cast<std::size_t>(m_data->edges.Extent()) : 0; }
std::size_t Shape::vertexCount() const { return m_data ? static_cast<std::size_t>(m_data->vertices.Extent()) : 0; }
std::size_t Shape::solidCount() const { return m_data ? m_data->solids : 0; }
const void* Shape::identity() const { return m_data.get(); }

const TopoDS_Shape& toOcct(const Shape& s) {
    static const TopoDS_Shape kNull;
    const ShapeData* d = shapeData(s);
    return d ? d->shape : kNull;
}

Shape fromOcct(const TopoDS_Shape& s) {
    if (s.IsNull()) return {};
    ensureKernelLogging();
    auto d = std::make_shared<ShapeData>();
    d->shape = s;
    TopExp::MapShapes(s, TopAbs_FACE, d->faces);
    TopExp::MapShapes(s, TopAbs_EDGE, d->edges);
    TopExp::MapShapes(s, TopAbs_VERTEX, d->vertices);
    ShapeIndexedMap solids;
    TopExp::MapShapes(s, TopAbs_SOLID, solids);
    d->solids = static_cast<std::size_t>(solids.Extent());
    return makeShape(std::move(d));
}

}  // namespace lvd::geom
