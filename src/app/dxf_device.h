// SPDX-License-Identifier: Apache-2.0
#pragma once
// QPaintDevice that turns QPainter calls into DXF entities (SPEC DRW-08), so every drawing sheet exports to DXF
// from the same painting code as the preview and the PDF. Device units are 1/`unitsPerMm` mm; the page is
// `widthMm` x `heightMm` with y down, written to DXF in millimetres with y up.
//
// Stroked outlines become POLYLINEs (curves flattened), text becomes TEXT with the painter's rotation. Fills
// without a pen, images and pixmaps are not written.

#include <QPaintDevice>
#include <QPaintEngine>

#include <memory>

#include "draw/dxf_writer.h"

namespace lvd::app {

class DxfPaintEngine;

class DxfPaintDevice final : public QPaintDevice {
public:
    DxfPaintDevice(double widthMm, double heightMm, double unitsPerMm);
    ~DxfPaintDevice() override;

    QPaintEngine* paintEngine() const override;
    draw::DxfWriter& writer() { return m_writer; }
    double unitsPerMm() const { return m_k; }
    double heightMm() const { return m_h; }

protected:
    int metric(PaintDeviceMetric m) const override;

private:
    double m_w, m_h, m_k;
    draw::DxfWriter m_writer;
    std::unique_ptr<DxfPaintEngine> m_engine;
};

}  // namespace lvd::app
