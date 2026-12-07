-- SPDX-License-Identifier: Apache-2.0
-- Generic hook-up wire by size, insulation, conductor class and colour (SPEC LIB-09): a wire described by its
-- specification instead of a manufacturer part, in AWG (30 to 4/0) or metric (0.14 to 50 mm2) sizes.
--
-- Part number: GEN-WIRE-<size>-<insulation>-C<class><B|T>-<colour>
--   GEN-WIRE-22AWG-PTFE-C2T-WH      22 AWG, PTFE, class 2 (stranded), tinned copper, white
--   GEN-WIRE-0.5MM2-PVC-C5B-RD      0.5 mm2, PVC, class 5 (flexible), bare copper, red
--   GEN-WIRE-1/0AWG-XLPE-C6T-BK     1/0 AWG, XLPE, class 6 (very flexible), tinned copper, black
-- Conductor classes are those of IEC 60228: 2 stranded, 5 flexible, 6 very flexible (fine strands, for moving parts
-- and vibration). Colour codes are those of IEC 60757 (GNYE: green-yellow, protective earth).
--
-- Sources and estimates:
--   AWG conductor diameter: d = 0.127 mm x 92^((36 - AWG) / 39) (ASTM B258 definition of the gauge); 1/0 = 0 ...
--   4/0 = -3. Cross-section = pi d^2 / 4.
--   Resistance: nominal, from the resistivity of annealed copper 17.241 ohm mm2/km at 20 C (IEC 60028),
--   x 1.02 for stranding and x 1.03 for tin coating. It is NOT the maximum of the IEC 60228 tables: TO VERIFY.
--   Outer diameter: stranded conductor 1.15 x the solid diameter, plus a typical wall per insulation that grows with
--   the size. Temperature ratings are typical for the insulation. Both are estimates: TO VERIFY against the data
--   sheet of the wire bought (they serve the bundle diameter, NET-18, until then).

local awg = { "30", "28", "26", "24", "22", "20", "18", "16", "14", "12", "10", "8", "6", "4", "2", "1",
              "1/0", "2/0", "3/0", "4/0" }
local mm2 = { "0.14", "0.25", "0.34", "0.5", "0.75", "1", "1.5", "2.5", "4", "6", "10", "16", "25", "35", "50" }
local insulation = {
  PVC  = { name = "PVC",       wall = 0.35, temp = 70 },
  PTFE = { name = "PTFE",      wall = 0.20, temp = 200 },
  ETFE = { name = "ETFE",      wall = 0.20, temp = 150 },
  SIL  = { name = "silicone",  wall = 0.45, temp = 180 },
  XLPE = { name = "XLPE",      wall = 0.30, temp = 125 },
}
local insulationOrder = { "PVC", "PTFE", "ETFE", "SIL", "XLPE" }
local classes = { ["2"] = "stranded", ["5"] = "flexible", ["6"] = "very flexible" }
local colours = {
  BK = "black", BN = "brown", RD = "red", OG = "orange", YE = "yellow", GN = "green", BU = "blue", VT = "violet",
  GY = "grey", WH = "white", GNYE = "green-yellow",
}
local colourOrder = { "BK", "BN", "RD", "OG", "YE", "GN", "BU", "VT", "GY", "WH", "GNYE" }

-- size token -> { label, area (mm2), awg (number or nil) }
local sizes, sizeOrder = {}, {}
for _, g in ipairs(awg) do
  local n = tonumber(g)
  if not n then n = 1 - tonumber(string.match(g, "^(%d)/0$")) end  -- 1/0 = 0, 2/0 = -1 ...
  local d = 0.127 * 92 ^ ((36 - n) / 39)
  local token = g .. "AWG"
  sizes[token] = { label = g .. " AWG", area = math.pi * d * d / 4, awg = n }
  sizeOrder[#sizeOrder + 1] = token
end
for _, a in ipairs(mm2) do
  local token = a .. "MM2"
  sizes[token] = { label = a .. " mm2", area = tonumber(a) }
  sizeOrder[#sizeOrder + 1] = token
end

local function round(v, digits)
  local m = 10 ^ digits
  return math.floor(v * m + 0.5) / m
end

local function values(order, label)
  local out = {}
  for _, k in ipairs(order) do out[#out + 1] = { value = k, label = label(k) } end
  return out
end

local function check(o)
  if not sizes[o.size] or not insulation[o.insulation] or not classes[o.class] or
     (o.conductor ~= "B" and o.conductor ~= "T") or not colours[o.color] then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "GEN-WIRE-" .. o.size .. "-" .. o.insulation .. "-C" .. o.class .. o.conductor .. "-" .. o.color
end

return {
  id = "generic_wire",
  family = "Generic wire",
  kind = "wire",
  manufacturer = "Generic",
  description = "Generic hook-up wire by size (AWG or mm2), insulation, conductor class and colour",
  options = {
    { key = "size", label = "Size", values = values(sizeOrder, function(k) return sizes[k].label end) },
    { key = "insulation", label = "Insulation", values = values(insulationOrder, function(k) return insulation[k].name end) },
    { key = "class", label = "Conductor class (IEC 60228)", values = {
        { value = "2", label = "Class 2, stranded" }, { value = "5", label = "Class 5, flexible" },
        { value = "6", label = "Class 6, very flexible (moving parts, vibration)" } } },
    { key = "conductor", label = "Conductor", values = { { value = "B", label = "Bare copper" },
                                                          { value = "T", label = "Tinned copper" } } },
    { key = "color", label = "Colour", values = values(colourOrder, function(k) return k .. " " .. colours[k] end) },
  },
  examples = { "GEN-WIRE-22AWG-PTFE-C2T-WH", "GEN-WIRE-0.5MM2-PVC-C5B-RD", "GEN-WIRE-1.5MM2-SIL-C6T-BK", "GEN-WIRE-1/0AWG-XLPE-C6T-GNYE" },

  decode = function(pn)
    local size, ins, class, cond, color = string.match(pn, "^GEN%-WIRE%-([%d%./]+[AM][WM][G2])%-(%u+)%-C(%d)([BT])%-(%u+)$")
    if not size or not sizes[size] or not insulation[ins] or not classes[class] or not colours[color] then return nil end
    return { size = size, insulation = ins, class = class, conductor = cond, color = color }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = function(o)
    check(o)
    local s, ins = sizes[o.size], insulation[o.insulation]
    local tinned = o.conductor == "T"
    local dc = 1.15 * math.sqrt(4 * s.area / math.pi)
    local od = dc + 2 * (ins.wall + 0.05 * dc)
    local attributes = {
      default_model = true,  -- LIB-13: a generic wire by specification, not a placeholder
      area_mm2 = round(s.area, 3),
      color = o.color,
      insulation = ins.name,
      conductor = (tinned and "tinned" or "bare") .. " copper",
      conductor_class = tonumber(o.class),
      od_mm = round(od, 2),
      r_ohm_km = round(17.241 / s.area * 1.02 * (tinned and 1.03 or 1.0), 2),
      temperature_max_c = ins.temp,
      to_verify = "outer diameter, resistance and temperature are typical estimates",
    }
    if s.awg then attributes.awg = s.awg end
    return {
      mpn = partNumber(o),
      description = string.format("Wire %s, %s, class %s (%s), %s copper, %s", s.label, ins.name, o.class,
        classes[o.class], tinned and "tinned" or "bare", colours[o.color]),
      attributes = attributes,
    }
  end,
}
