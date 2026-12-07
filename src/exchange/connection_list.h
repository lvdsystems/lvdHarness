// SPDX-License-Identifier: Apache-2.0
#pragma once
// Connection list workbook (SPEC IO-08): the harness as a document for the customer, in the layout of the LVD
// "Lista di connessione": a HEADER sheet (document data and change history) and a connections sheet (connector
// list with part numbers, manufacturers and backshells, the harness notes, then one row per wire from connector
// and pin to connector and pin in the direction of the wire, with cable type, twisted pair polarity, note and net,
// and optionally the unused pins of the "from" connectors as N.C. rows). Qt-free; the texts come in `ConnectionListText` so the application can pass
// them translated.

#include <string>
#include <vector>

#include "core/harness.h"
#include "core/units.h"
#include "lib/library.h"
#include "table/table.h"

namespace lvd::exchange {

// Every text written in the workbook (English defaults).
struct ConnectionListText {
    std::string headerSheet = "HEADER", connectionsSheet = "CONNECTIONS";
    std::string documentNameLabel = "Document Name:", documentName = "Connection list", documentCode = "Document code";
    std::string version = "Version:", revision = "Revision:", status = "Status:", date = "Date:";
    std::string projectRef = "Project Ref", project = "Project:", customer = "Customer", customerRef = "Customer Reference";
    std::string changeHistory = "Change history", hVersion = "VERSION", hRevision = "REVISION", hDate = "DATE", hAuthor = "Author",
                hApproved = "Approved by", hDescription = "Description";
    std::string released = "Released", draft = "Draft";
    std::string connectorList = "Connector list", name = "Name", partNumber = "Part Number", manufacturer = "Manuf.",
                backshell = "Backshell";
    std::string notes = "Notes";
    std::string connectionList = "Connection list", cableType = "Cable type", fromConnector = "From connector",
                toConnector = "To connector";
    std::string id = "ID", wire = "Wire", awg = "AWG", ref = "Ref", pin = "Pin", note = "Note", net = "Net";
    std::string positive = "Pos.", negative = "Neg.", notConnected = "N.C.", flatCable = "Flat cable", twisted = "TW";
};

// Document data the harness itself does not hold (the project and the customer).
struct ConnectionListInfo {
    std::string title;  // HEADER title, e.g. "MAS/OAS - W202"; empty: the harness part number and title
    std::string project, projectRef, customer, customerRef, documentCode;
    bool unusedPins = true;  // the free cavities of the connectors the rows start from, as N.C. rows
};

// Wire sizes follow `u` (AWG or mm²); lengths are not part of the list.
std::vector<table::Sheet> connectionListSheets(const core::Harness& h, const lib::Library* library, const core::Units& u = {},
                                               const ConnectionListInfo& info = {}, const ConnectionListText& text = {});

}  // namespace lvd::exchange
