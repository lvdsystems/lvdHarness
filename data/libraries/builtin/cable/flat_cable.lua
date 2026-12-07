-- SPDX-License-Identifier: Apache-2.0
-- Generic flat (ribbon) cable, round conductors on a fixed pitch (SPEC NET-22, LIB-13).
--
-- Part number: GEN-FC-<pitch>-<conductors>[-R]
--   pitch       0.635, 1.00, 1.27, 2.00 or 2.54 mm
--   conductors  2 to 100
--   -R          rainbow colour code (10 colours repeating); without it grey with conductor 1 marked red
--   GEN-FC-1.27-40       40 conductors, 1.27 mm, 28 AWG, grey (2.54 mm two-row IDC headers, DIN 41651)
--   GEN-FC-0.635-68-R    68 conductors, 0.635 mm, 30 AWG, rainbow
-- The gauge is the one usual for the pitch (below); another gauge is a company part.
--
-- A default model (attribute default_model): no manufacturer part. Width = conductors x pitch. Thickness, the
-- gauge per pitch and the minimum bend radius (10 x thickness, across the flat side) are typical of
-- commercial ribbon cable: TO VERIFY against the cable used (e.g. UL AWM style 2651). The bundle diameter counts the
-- cable as the circle of the same area (od_mm), an estimate.

local pitches = {
  ["0.635"] = { awg = 30, thickness = 0.65 },
  ["1.00"]  = { awg = 28, thickness = 0.80 },
  ["1.27"]  = { awg = 28, thickness = 0.90 },
  ["2.00"]  = { awg = 26, thickness = 1.05 },
  ["2.54"]  = { awg = 24, thickness = 1.30 },
}
local pitchOrder = { "0.635", "1.00", "1.27", "2.00", "2.54" }
local rainbow = { "BN", "RD", "OG", "YE", "GN", "BU", "VT", "GY", "WH", "BK" }

local function round3(v)
  return math.floor(v * 1000 + 0.5) / 1000
end


local function check(o)
  local n = tonumber(o.conductors)
  if not pitches[o.pitch] or not n or n < 2 or n > 100 or n ~= math.floor(n)
     or (o.colors ~= "GY" and o.colors ~= "R") then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "GEN-FC-" .. o.pitch .. "-" .. o.conductors .. (o.colors == "R" and "-R" or "")
end

local function build(o)
  check(o)
  local n = tonumber(o.conductors)
  local pitch = tonumber(o.pitch)
  local t = pitches[o.pitch].thickness
  local width = n * pitch
  local od = math.sqrt(4 * width * t / math.pi)
  local colors = {}
  for k = 1, n do
    if o.colors == "R" then colors[k] = rainbow[(k - 1) % 10 + 1]
    else colors[k] = (k == 1) and "GY/RD" or "GY" end
  end
  return {
    mpn = partNumber(o),
    description = string.format("Flat cable, %d conductors, %s mm pitch, %d AWG, %s", n, o.pitch, pitches[o.pitch].awg,
      o.colors == "R" and "rainbow" or "grey, conductor 1 red"),
    attributes = {
      default_model = true,
      flat = true,
      conductors = n,
      pitch_mm = pitch,
      awg = pitches[o.pitch].awg,
      width_mm = round3(width),
      thickness_mm = t,
      od_mm = round3(od),
      min_bend_ratio = round3(10 * t / od),
      core_colors = colors,
      stripe = o.colors == "R" and nil or "RD",
      to_verify = "thickness, gauges and minimum bend radius are typical: TO VERIFY against the cable data sheet",
    },
  }
end

local pitchValues = {}
for _, p in ipairs(pitchOrder) do pitchValues[#pitchValues + 1] = { value = p, label = p .. " mm" } end
local conductorValues = {}
for n = 2, 100 do conductorValues[#conductorValues + 1] = { value = tostring(n), label = tostring(n) } end


return {
  id = "flat_cable",
  family = "Flat cable",
  kind = "cable",
  manufacturer = "Generic",
  description = "Generic flat (ribbon) cable, 0.635 to 2.54 mm pitch, 2 to 100 conductors",
  options = {
    { key = "pitch", label = "Pitch", values = pitchValues },
    { key = "conductors", label = "Conductors", values = conductorValues },
    { key = "colors", label = "Colours", values = { { value = "GY", label = "Grey, conductor 1 red" },
                                                   { value = "R", label = "Rainbow" } } },
  },
  examples = { "GEN-FC-1.27-10", "GEN-FC-1.27-40", "GEN-FC-0.635-68-R", "GEN-FC-1.00-20", "GEN-FC-2.00-34", "GEN-FC-2.54-8-R" },

  decode = function(pn)
    local pitch, n, r = string.match(pn, "^GEN%-FC%-([%d%.]+)%-(%d+)(%-?R?)$")
    if not pitch or not pitches[pitch] then return nil end
    if r ~= "" and r ~= "-R" then return nil end
    if tostring(tonumber(n)) ~= n then return nil end  -- one part number per part
    local o = { pitch = pitch, conductors = n, colors = (r == "-R") and "R" or "GY" }
    if not pcall(check, o) then return nil end
    return o
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
