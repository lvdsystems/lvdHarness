-- SPDX-License-Identifier: Apache-2.0
-- Crimp ring and fork (spade) terminals, insulated or not (SPEC LIB-13, NET-11).
--
-- Part number: GEN-<RING|FORK>-<RD|BU|YE>-<M3..M10>[-N]
--   RD / BU / YE   wire range by the common colour code: red 0.5-1.5 mm2 (22-16 AWG), blue 1.5-2.5 mm2 (16-14 AWG),
--                  yellow 4-6 mm2 (12-10 AWG)
--   M3 .. M10      stud size
--   -N             uninsulated (the colour then only names the wire range)
--   GEN-RING-RD-M4     ring, red, M4 stud, insulated
--   GEN-FORK-BU-M5-N   fork, blue range, M5 stud, uninsulated
--
-- A default model (attribute default_model); the strip length and the stud availability per size: TO VERIFY against
-- the terminal and crimp tool used.

local ranges = {
  RD = { min = 0.5, max = 1.5, awg = { 16, 22 }, strip = 5.0 },
  BU = { min = 1.5, max = 2.5, awg = { 14, 16 }, strip = 6.0 },
  YE = { min = 4.0, max = 6.0, awg = { 10, 12 }, strip = 8.0 },
}
local studs = { "M3", "M4", "M5", "M6", "M8", "M10" }

local function isOneOf(v, list)
  for _, x in ipairs(list) do if x == v then return true end end
  return false
end

local function check(o)
  if (o.type ~= "RING" and o.type ~= "FORK") or not ranges[o.range] or not isOneOf(o.stud, studs)
     or (o.insulated ~= "I" and o.insulated ~= "N") then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "GEN-" .. o.type .. "-" .. o.range .. "-" .. o.stud .. (o.insulated == "N" and "-N" or "")
end

local function build(o)
  check(o)
  local r = ranges[o.range]
  local insulated = o.insulated == "I"
  return {
    mpn = partNumber(o),
    description = string.format("%s terminal, %s stud, %g-%g mm2%s", o.type == "RING" and "Ring" or "Fork", o.stud, r.min, r.max,
      insulated and (", insulated " .. o.range) or ", uninsulated"),
    attributes = {
      default_model = true,
      terminal_type = o.type == "RING" and "ring" or "spade",
      stud = o.stud,
      area_min_mm2 = r.min,
      area_max_mm2 = r.max,
      awg = r.awg,
      insulated = insulated,
      color = insulated and o.range or nil,
      strip_mm = r.strip,
      to_verify = "strip length and stud availability per size: TO VERIFY",
    },
  }
end

local studValues = {}
for _, s in ipairs(studs) do studValues[#studValues + 1] = { value = s, label = s } end

return {
  id = "ring_terminal",
  family = "Crimp terminal",
  kind = "terminal",
  manufacturer = "Generic",
  description = "Crimp ring and fork terminals, red / blue / yellow wire ranges, M3 to M10 studs",
  options = {
    { key = "type", label = "Type", values = { { value = "RING", label = "Ring" }, { value = "FORK", label = "Fork" } } },
    { key = "range", label = "Wire range", values = { { value = "RD", label = "Red, 0.5-1.5 mm2" }, { value = "BU", label = "Blue, 1.5-2.5 mm2" },
                                                     { value = "YE", label = "Yellow, 4-6 mm2" } } },
    { key = "stud", label = "Stud", values = studValues },
    { key = "insulated", label = "Insulation", values = { { value = "I", label = "Insulated" }, { value = "N", label = "Uninsulated" } } },
  },
  examples = { "GEN-RING-RD-M4", "GEN-RING-YE-M8", "GEN-FORK-BU-M5-N", "GEN-RING-BU-M10" },

  decode = function(pn)
    local t, range, stud, n = string.match(pn, "^GEN%-(%u+)%-(%u%u)%-(M%d+)(%-?N?)$")
    if not t or (t ~= "RING" and t ~= "FORK") or not ranges[range] or not isOneOf(stud, studs) then return nil end
    if n ~= "" and n ~= "-N" then return nil end
    return { type = t, range = range, stud = stud, insulated = (n == "-N") and "N" or "I" }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
