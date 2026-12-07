-- SPDX-License-Identifier: Apache-2.0
-- Generic IDC (insulation displacement) connectors for flat cable: one or two rows (SPEC NET-23, LIB-13).
--
-- Part number: GEN-IDC-<rows>X<ways per row>-<pitch>-<S|P>
--   rows        1 or 2
--   ways        2 to 50 per row
--   pitch       contact pitch 2.54, 2.00 or 1.27 mm; the cable pitch is half of it on two rows, the same on one row
--   S / P       socket contacts (the usual cable socket, onto a box header) / pin contacts (cable plug)
--   GEN-IDC-2X20-2.54-S    40-way socket for 1.27 mm flat cable, the classic box-header socket
--   GEN-IDC-2X25-1.27-S    50-way socket for 0.635 mm flat cable
--   GEN-IDC-1X10-2.54-S    10-way single-row socket for 2.54 mm flat cable
--
-- Contacts are numbered as the conductors: two rows zig-zag (1 row A, 2 row B, 3 row A ...), conductor n on contact n
-- (DIN 41651 / IEC 60603-13 for 2.54 mm two-row; the same rule assumed for 2.00 and 1.27 mm: TO VERIFY). One row:
-- contact n, conductor n. A default model (attribute default_model); the body envelope is typical: TO VERIFY.
-- Cavity coordinates: mating-face view, contact 1 top left on the pin side, the socket the mirror image.

local pitches = { ["2.54"] = 2.54, ["2.00"] = 2.00, ["1.27"] = 1.27 }
local pitchOrder = { "2.54", "2.00", "1.27" }

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

local function check(o)
  local rows, ways = tonumber(o.rows), tonumber(o.ways)
  if (rows ~= 1 and rows ~= 2) or not ways or ways < 2 or ways > 50 or ways ~= math.floor(ways) or not pitches[o.pitch]
     or (o.gender ~= "S" and o.gender ~= "P") then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "GEN-IDC-" .. o.rows .. "X" .. o.ways .. "-" .. o.pitch .. "-" .. o.gender
end

local function build(o)
  check(o)
  local rows, ways, p = tonumber(o.rows), tonumber(o.ways), pitches[o.pitch]
  local n = rows * ways
  local mirror = (o.gender == "S") and -1 or 1
  local cavities, map = {}, {}
  for k = 1, n do
    local col, row
    if rows == 2 then col, row = math.floor((k - 1) / 2) + 1, (k - 1) % 2 + 1 else col, row = k, 1 end
    local x = (col - (ways + 1) / 2) * p * mirror
    local y = rows == 2 and ((row == 1) and p / 2 or -p / 2) or 0
    cavities[k] = { name = tostring(k), x = round3(x), y = round3(y) }
    map[k] = tostring(k)
  end
  local w, h = ways * p + 5.0, rows * p + 4.0
  return {
    mpn = partNumber(o),
    description = string.format("IDC %s for flat cable, %d ways in %d row%s, %s mm pitch (cable %s mm)",
      o.gender == "S" and "socket" or "plug", n, rows, rows == 2 and "s" or "", o.pitch,
      string.format("%g", rows == 2 and p / 2 or p)),
    attributes = {
      default_model = true,
      contacts = n,
      termination = "idc",
      cable_pitch_mm = rows == 2 and p / 2 or p,
      conductor_map = map,
      -- The flat cable lies across the rear of the body (under the strain relief), its width along the rows, and
      -- leaves at the side (face y); a connector along the cable has it entering at the other side (R3D-11).
      exit_point = { 0, round3(h / 2), 9.0 },
      exit_dir = { 0, 1, 0 },
      to_verify = "body envelope typical; contact numbering by DIN 41651, assumed for 2.00 and 1.27 mm",
    },
    connector = {
      gender = (o.gender == "P") and "pin" or "socket",
      face = { shape = "rectangular", width = round3(w), height = round3(h) },
      cavities = cavities,
      body = {
        { type = "box", x = 0, y = 0, z = 4.5, w = round3(w), h = round3(h), d = 9.0 },
        { type = "box", x = 0, y = 0, z = 10.0, w = round3(w), h = round3(h * 0.6), d = 2.0 },  -- strain relief
      },
    },
  }
end

local rowValues = { { value = "1", label = "One row" }, { value = "2", label = "Two rows" } }
local wayValues = {}
for k = 2, 50 do wayValues[#wayValues + 1] = { value = tostring(k), label = tostring(k) } end
local pitchValues = {}
for _, v in ipairs(pitchOrder) do pitchValues[#pitchValues + 1] = { value = v, label = v .. " mm" } end

return {
  id = "idc_header",
  family = "IDC",
  kind = "connector",
  manufacturer = "Generic",
  description = "Generic IDC connector for flat cable, one or two rows, 2.54 / 2.00 / 1.27 mm pitch",
  options = {
    { key = "rows", label = "Rows", values = rowValues },
    { key = "ways", label = "Ways per row", values = wayValues },
    { key = "pitch", label = "Contact pitch", values = pitchValues },
    { key = "gender", label = "Contacts", values = { { value = "S", label = "Sockets" }, { value = "P", label = "Pins" } } },
  },
  examples = { "GEN-IDC-2X5-2.54-S", "GEN-IDC-2X20-2.54-S", "GEN-IDC-2X25-1.27-S", "GEN-IDC-2X17-2.00-P", "GEN-IDC-1X10-2.54-S" },

  decode = function(pn)
    local rows, ways, pitch, gender = string.match(pn, "^GEN%-IDC%-(%d)X(%d+)%-([%d%.]+)%-([SP])$")
    if not rows or tostring(tonumber(ways)) ~= ways then return nil end
    local o = { rows = rows, ways = ways, pitch = pitch, gender = gender }
    if not pcall(check, o) then return nil end
    return o
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
