-- SPDX-License-Identifier: Apache-2.0
-- Wire end ferrules, insulated (DIN 46228-4 type) and uninsulated (DIN 46228-1 type) (SPEC LIB-13, NET-11).
--
-- Part number: GEN-FER-<cross-section>-<sleeve length>[-N]
--   cross-section  0.25 to 16 mm2
--   sleeve length  6, 8, 10, 12 or 18 mm (the metal sleeve)
--   -N             uninsulated; without it insulated (plastic collar)
--   GEN-FER-0.5-8      0.5 mm2, 8 mm sleeve, insulated
--   GEN-FER-2.5-10-N   2.5 mm2, 10 mm sleeve, uninsulated
--
-- A default model (attribute default_model). Strip length: the sleeve length for an uninsulated ferrule, the sleeve
-- plus 2 mm (into the collar) for an insulated one. The collar colours follow the common DIN 46228-4 code; the
-- colours, the strip lengths and the availability of each length per cross-section: TO VERIFY against the ferrule and
-- crimp tool used.

local areas = { "0.25", "0.34", "0.5", "0.75", "1", "1.5", "2.5", "4", "6", "10", "16" }
local colours = { ["0.25"] = "VT", ["0.34"] = "TQ", ["0.5"] = "WH", ["0.75"] = "GY", ["1"] = "RD", ["1.5"] = "BK",
                  ["2.5"] = "BU", ["4"] = "GY", ["6"] = "YE", ["10"] = "RD", ["16"] = "BU" }
local lengths = { "6", "8", "10", "12", "18" }

local function isOneOf(v, list)
  for _, x in ipairs(list) do if x == v then return true end end
  return false
end

local function check(o)
  if not isOneOf(o.area, areas) or not isOneOf(o.length, lengths) or (o.insulated ~= "I" and o.insulated ~= "N") then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "GEN-FER-" .. o.area .. "-" .. o.length .. (o.insulated == "N" and "-N" or "")
end

local function build(o)
  check(o)
  local insulated = o.insulated == "I"
  local L = tonumber(o.length)
  return {
    mpn = partNumber(o),
    description = string.format("Wire end ferrule %s mm2, %d mm, %s", o.area, L,
      insulated and ("insulated, " .. colours[o.area]) or "uninsulated"),
    attributes = {
      default_model = true,
      terminal_type = "ferrule",
      area_mm2 = tonumber(o.area),
      sleeve_mm = L,
      insulated = insulated,
      color = insulated and colours[o.area] or nil,
      strip_mm = insulated and L + 2 or L,
      to_verify = "collar colour, strip length and the length range per cross-section: TO VERIFY",
    },
  }
end

local function values(list, suffix)
  local out = {}
  for _, v in ipairs(list) do out[#out + 1] = { value = v, label = v .. (suffix or "") } end
  return out
end

return {
  id = "ferrule",
  family = "Ferrule",
  kind = "terminal",
  manufacturer = "Generic",
  description = "Wire end ferrules (DIN 46228 types), insulated or not, 0.25 to 16 mm2",
  options = {
    { key = "area", label = "Cross-section", values = values(areas, " mm2") },
    { key = "length", label = "Sleeve length", values = values(lengths, " mm") },
    { key = "insulated", label = "Collar", values = { { value = "I", label = "Insulated" }, { value = "N", label = "Uninsulated" } } },
  },
  examples = { "GEN-FER-0.5-8", "GEN-FER-1.5-8", "GEN-FER-2.5-10-N", "GEN-FER-16-18" },

  decode = function(pn)
    local area, length, n = string.match(pn, "^GEN%-FER%-([%d%.]+)%-(%d+)(%-?N?)$")
    if not area or not isOneOf(area, areas) or not isOneOf(length, lengths) then return nil end
    if n ~= "" and n ~= "-N" then return nil end
    return { area = area, length = length, insulated = (n == "-N") and "N" or "I" }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
