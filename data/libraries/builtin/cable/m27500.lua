-- SPDX-License-Identifier: Apache-2.0
-- Cable to MIL-DTL-27500H (10 December 1997): shielded and/or jacketed multi-conductor cable built from a basic
-- wire (SPEC LIB-09).
--
-- Part number: M27500<method><AWG><wire><conductors><shield><jacket>, e.g. M27500-22SB2T23
--   method      "-" preferred identification, Table III A, shield coverage 85 %   (1.2.1.1)
--               "F" preferred identification, Table III B, 85 %
--               "C" preferred identification, Table III A, 90 %;  "H" Table III B, 90 %
--   AWG         two digits, all conductors the same size (1.2.1.2)
--   wire        basic wire specification symbol, Table I (SB = M22759/32, TE = M22759/16 ...)
--   conductors  1 to 15 (shielded), 2 to 15 (unshielded); 10 to 15 only for AWG 12 and smaller (1.2.1.4)
--   shield      Table IA: single shield symbol, or double shield symbol (two shields)
--   jacket      Table IB: single jacket symbol 00..24 (double jacket symbols 50..74 are decoded too)
-- Core colours: Table III A (methods - and C) or Table III B (F and H), wire 1 first.
-- Optional identification methods A, B, D, E, G, J, K, L, M, N are decoded but not offered in the configurator.

local wireSpec = {
  -- Table I, first column
  A = "MIL-W-5086/1", AA = "MIL-W-5086/5", AB = "MIL-W-5086/6", AD = "MIL-W-5086/7", B = "MIL-W-5086/2",
  C = "MIL-W-5086/3", CA = "M22759/13", CB = "M22759/14", CC = "M22759/15", E = "M22759/2", EA = "M22759/1",
  F = "MIL-W-8777 (MS27110)", H = "MIL-W-8777 (MS25471)", JA = "MIL-W-25038/1", JB = "M22759/28", JC = "M22759/29",
  JD = "M22759/30", JE = "M22759/31", JF = "MIL-W-25038/3", LE = "M22759/9", LH = "M22759/10",
  MD = "M81044/5", ME = "M81044/6", MF = "M81044/7", MG = "M81044/8", MH = "M81044/9", MJ = "M81044/10",
  MK = "M81044/11", ML = "M81044/12", MM = "M81044/13", MR = "M81381/7", MS = "M81381/8", MT = "M81381/9",
  MV = "M81381/10", MW = "M81381/11", MY = "M81381/12", NA = "M81381/13", NB = "M81381/14", NE = "M81381/17",
  NF = "M81381/18", NG = "M81381/19", NH = "M81381/20",
  -- Table I, second column
  NK = "M81381/21", NL = "M81381/22", P = "MIL-W-5086/4", RA = "M22759/3", RB = "M22759/4", RC = "M22759/11",
  RE = "M22759/12", SA = "M22759/7", SB = "M22759/32", SC = "M22759/33", SD = "M22759/34", SE = "M22759/35",
  SM = "M22759/41", SN = "M22759/42", SP = "M22759/43", SR = "M22759/44", SS = "M22759/45", ST = "M22759/46",
  TA = "M22759/8", TE = "M22759/16", TF = "M22759/17", TG = "M22759/18", TH = "M22759/19", TK = "M22759/20",
  TL = "M22759/21", TM = "M22759/22", TN = "M22759/23", VA = "M22759/5", WA = "M22759/6", WB = "M22759/80",
  WC = "M22759/81", WE = "M22759/82", WF = "M22759/83", WG = "M22759/84", WH = "M22759/85", WJ = "M22759/86",
  WK = "M22759/87", WL = "M22759/88", WM = "M22759/89", WN = "M22759/90", WP = "M22759/91", WR = "M22759/92",
}

-- Table IA: material, single symbol, double symbol, maximum temperature (information only).
local shields = {
  { "No shield", "U", nil, nil },
  { "Tin-coated copper, round", "T", "V", 150 },
  { "Silver-coated copper, round", "S", "W", 200 },
  { "Nickel-coated copper, round", "N", "Y", 260 },
  { "Stainless steel, round", "F", "Z", 400 },
  { "Heavy nickel-coated copper, round", "C", "R", 400 },
  { "Silver-coated high strength copper alloy, round", "M", "K", 200 },
  { "Nickel-coated high strength copper alloy, round", "P", "L", 260 },
  { "Silver-coated copper, flat", "G", "A", 200 },
  { "Silver-coated high strength copper alloy, flat", "H", "B", 200 },
  { "Nickel-coated copper, flat", "*", "#", 260 },
  { "Tin-coated copper, flat", "J", "D", 150 },
  { "Nickel-coated high strength copper alloy, flat", "E", "X", 260 },
  { "Nickel-chromium alloy, flat", "I", "Q", 400 },
}
local shieldBySymbol = {}
for _, s in ipairs(shields) do
  shieldBySymbol[s[2]] = { material = s[1], double = false, temp = s[4] }
  if s[3] then shieldBySymbol[s[3]] = { material = s[1], double = true, temp = s[4] } end
end

-- Table IB: single symbol, material, temperature; the double symbol is single + 50.
local jackets = {
  { "00", "No jacket" }, { "01", "Extruded white PVC (not for aerospace)", 90 }, { "02", "Extruded clear polyamide", 105 },
  { "03", "White polyamide braid, polyamide finisher, over polyester tape", 105 },
  { "04", "Polyester braid, high temperature finisher, over polyester tape", 150 },
  { "05", "Extruded clear FEP", 200 }, { "06", "Extruded or taped white PTFE", 260 },
  { "07", "PTFE treated glass braid over PTFE tape", 260 }, { "08", "Crosslinked white extruded PVF2", 150 },
  { "09", "Extruded white FEP", 200 }, { "10", "Extruded clear PVF2", 125 },
  { "11", "Polyimide/FEP tape, FEP outer surface", 200 }, { "12", "Polyimide/FEP tape, polyimide outer surface", 200 },
  { "14", "Extruded white ETFE", 150 }, { "15", "Extruded clear ETFE", 150 },
  { "16", "Aromatic polyamide braid over PTFE tape", 200 }, { "17", "White extruded ECTFE (inactive for new design)", 150 },
  { "18", "Clear extruded ECTFE (inactive for new design)", 150 }, { "20", "Extruded white PFA", 260 },
  { "21", "Extruded clear PFA", 260 }, { "22", "Polyimide/FEP tape, opaque polyimide outer surface", 200 },
  { "23", "White crosslinked extruded modified ETFE (XLETFE)", 200 },
  { "24", "White PTFE tape over polyimide/FEP tape", 200 },
}
local jacketBySymbol = {}
for _, j in ipairs(jackets) do
  jacketBySymbol[j[1]] = { material = j[2], double = false, temp = j[3] }
  if j[1] ~= "00" then
    jacketBySymbol[string.format("%02d", tonumber(j[1]) + 50)] = { material = j[2], double = true, temp = j[3] }
  end
end

-- Table III A and III B, as wire colour codes (white base with tracers written "WH/BU").
local coloursA = { "WH", "BU", "OG", "GN", "RD", "BK", "YE", "VT", "GY", "BN", "WH/BU", "WH/OG", "WH/GN", "WH/RD", "WH/BK" }
local coloursB = { "RD", "BU", "YE", "GN", "WH", "BK", "BN", "OG", "VT", "GY", "RD/WH", "BU/WH", "YE/WH", "GN/WH", "BK/WH" }

local methods = {
  ["-"] = { coverage = 85, table = "A", preferred = true }, F = { coverage = 85, table = "B", preferred = true },
  C = { coverage = 90, table = "A", preferred = true }, H = { coverage = 90, table = "B", preferred = true },
  A = { coverage = 85, table = "A" }, G = { coverage = 85, table = "B" }, B = { coverage = 85, table = "C" },
  K = { coverage = 85, table = "-" }, L = { coverage = 85, table = "-" }, D = { coverage = 90, table = "A" },
  J = { coverage = 90, table = "B" }, E = { coverage = 90, table = "C" }, M = { coverage = 90, table = "-" },
  N = { coverage = 90, table = "-" },
}
local gauges = { "26", "24", "22", "20", "18", "16", "14", "12", "10" }
local gaugeSet = {}
for _, g in ipairs(gauges) do gaugeSet[g] = true end

local function valid(o)
  local m, s, j = methods[o.method], shieldBySymbol[o.shield], jacketBySymbol[o.jacket]
  local n = tonumber(o.conductors)
  if not m or not s or not j or not gaugeSet[o.awg] or not wireSpec[o.wire] or not n then return false end
  if n < 1 or n > 15 then return false end
  if o.shield == "U" and n < 2 then return false end           -- unshielded: 2 to 15 wires
  if n >= 10 and tonumber(o.awg) < 12 then return false end     -- 10 to 15 wires: AWG 12 and smaller
  if j.double and not s.double then return false end            -- a double jacket sits between two shields
  return true
end

local function partNumber(o)
  return "M27500" .. o.method .. o.awg .. o.wire .. o.conductors .. o.shield .. o.jacket
end

-- Configurator values.
local wireValues = {}
local symbols = {}
for k in pairs(wireSpec) do symbols[#symbols + 1] = k end
table.sort(symbols, function(a, b)  -- the common M22759 types first
  local pa, pb = string.sub(a, 1, 1) == "S" or string.sub(a, 1, 1) == "T", string.sub(b, 1, 1) == "S" or string.sub(b, 1, 1) == "T"
  if pa ~= pb then return pa end
  return a < b
end)
for _, k in ipairs(symbols) do wireValues[#wireValues + 1] = { value = k, label = k .. "  " .. wireSpec[k] } end
local conductorValues = {}
for n = 2, 15 do conductorValues[#conductorValues + 1] = tostring(n) end
conductorValues[#conductorValues + 1] = "1"
local shieldValues = {}
for _, s in ipairs({ "T", "S", "N", "F", "C", "M", "P", "G", "H", "*", "J", "E", "I", "U" }) do
  shieldValues[#shieldValues + 1] = { value = s, label = s .. "  single shield, " .. shieldBySymbol[s].material }
end
for _, s in ipairs({ "V", "W", "Y", "Z", "R", "K", "L", "A", "B", "#", "D", "X", "Q" }) do
  shieldValues[#shieldValues + 1] = { value = s, label = s .. "  double shield, " .. shieldBySymbol[s].material }
end
local jacketValues = {}
for _, j in ipairs({ "23", "14", "15", "05", "09", "06", "07", "11", "12", "22", "24", "20", "21", "16", "08", "10",
                     "02", "03", "04", "17", "18", "01", "00" }) do
  jacketValues[#jacketValues + 1] = { value = j, label = j .. "  " .. jacketBySymbol[j].material }
end

local function check(o)
  if not valid(o) then error("invalid combination", 3) end
end

return {
  id = "m27500",
  family = "M27500",
  kind = "cable",
  manufacturer = "MIL-spec (various)",
  description = "Cable to MIL-DTL-27500H, shielded and/or jacketed, 1 to 15 conductors",
  options = {
    { key = "method", label = "Identification and coverage", values = {
        { value = "-", label = "-  Table III A colours, 85 % shield coverage" },
        { value = "C", label = "C  Table III A colours, 90 % shield coverage" },
        { value = "F", label = "F  Table III B colours, 85 % shield coverage" },
        { value = "H", label = "H  Table III B colours, 90 % shield coverage" } } },
    { key = "awg", label = "Conductor size (AWG)", values = { "22", "24", "26", "20", "18", "16", "14", "12", "10" } },
    { key = "wire", label = "Basic wire", values = wireValues },
    { key = "conductors", label = "Conductors", values = conductorValues },
    { key = "shield", label = "Shield", values = shieldValues },
    { key = "jacket", label = "Jacket", values = jacketValues },
  },
  examples = { "M27500-22SB2T23", "M27500-24SC3S23", "M27500-20TG1T14", "M27500C22SB4U00", "M27500-22SB2V23" },

  decode = function(pn)
    local method, awg, wire, n, shield, jacket = string.match(pn, "^M27500([%-FCHAGBKLDJEMN])(%d%d)(%u%u?)(%d%d?)([%u%*#])(%d%d)$")
    if not method then return nil end
    local o = { method = method, awg = awg, wire = wire, conductors = tostring(tonumber(n)), shield = shield, jacket = jacket }
    if not valid(o) then return nil end
    return o
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = function(o)
    check(o)
    local m, s, j = methods[o.method], shieldBySymbol[o.shield], jacketBySymbol[o.jacket]
    local n = tonumber(o.conductors)
    local colours = {}
    local seq = m.table == "B" and coloursB or (m.table == "A" and coloursA or nil)
    for i = 1, n do colours[i] = seq and seq[i] or "" end
    if n == 1 and seq then colours[1] = "WH" end  -- a single conductor is basic (white) in both tables
    local shieldText = o.shield == "U" and "unshielded" or ((s.double and "double " or "") .. "shield " .. string.lower(s.material) ..
                       ", " .. m.coverage .. " % coverage")
    local jacketText = o.jacket == "00" and "no jacket" or ((j.double and "double jacket " or "jacket ") .. string.lower(j.material))
    local temps = {}
    if s.temp then temps[#temps + 1] = s.temp end
    if j.temp then temps[#temps + 1] = j.temp end
    local maxTemp = nil
    for _, t in ipairs(temps) do maxTemp = maxTemp and math.min(maxTemp, t) or t end
    return {
      mpn = partNumber(o),
      description = string.format("Cable M27500, %d x %s AWG %s, %s, %s", n, o.awg, wireSpec[o.wire], shieldText, jacketText),
      attributes = {
        awg = tonumber(o.awg), conductors = n, basic_wire = wireSpec[o.wire], shield = o.shield ~= "U",
        double_shield = s.double, shield_material = s.material, shield_coverage_percent = o.shield ~= "U" and m.coverage or 0,
        jacket = o.jacket, jacket_material = j.material, core_colors = colours,
        shield_jacket_temperature_max_c = maxTemp,
      },
    }
  end,
}
