-- SPDX-License-Identifier: Apache-2.0
-- Generic connector with n ways on a rectangular grid (SPEC LIB-09): a placeholder while the real part is not
-- chosen yet. It has a face view, cavities and a body, so routing, checks and drawings work; the BOM lists it as
-- "TO DEFINE" and CHK-10 warns about it (attribute generic = true).
--
-- Part number: GEN-CONN-<rows>X<ways per row>-<pitch>-<P|S>[-A]
--   GEN-CONN-1X4-2.54-P     4 ways in one row, 2.54 mm pitch, pin contacts, cavities 1..4
--   GEN-CONN-2X8-2.00-S-A   16 ways in two rows, 2.00 mm pitch, socket contacts, cavities A1..A8, B1..B8
-- Cavity coordinates are mm in the mating-face view, origin at the centre. Pin inserts number left to right, top
-- row first; socket inserts are the mirror image (same rule as the D-Sub generator). Contact sizes and wire ranges
-- are unknown (no AWG check). The body is one box around the grid: an envelope, not a real shape.

local rowValues, colValues = {}, {}
for r = 1, 4 do rowValues[#rowValues + 1] = { value = tostring(r), label = r == 1 and "1 row" or (r .. " rows") } end
for c = 1, 40 do colValues[#colValues + 1] = tostring(c) end
local pitches = { "1.27", "2.00", "2.54", "3.96", "5.08" }
local pitchSet = {}
for _, p in ipairs(pitches) do pitchSet[p] = true end
local letters = "ABCD"

local function check(o)
  local rows, cols = tonumber(o.rows), tonumber(o.ways)
  if not rows or rows < 1 or rows > 4 or rows % 1 ~= 0 or not cols or cols < 1 or cols > 40 or cols % 1 ~= 0
     or not pitchSet[o.pitch] or (o.gender ~= "P" and o.gender ~= "S") or (o.naming ~= "N" and o.naming ~= "A") then
    error("invalid options", 3)
  end
  return rows, cols
end

local function partNumber(o)
  local s = "GEN-CONN-" .. o.rows .. "X" .. o.ways .. "-" .. o.pitch .. "-" .. o.gender
  if o.naming == "A" then s = s .. "-A" end
  return s
end

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

return {
  id = "generic_connector",
  family = "Generic",
  kind = "connector",
  manufacturer = "Generic",
  description = "Generic connector, 1 to 4 rows of 1 to 40 ways (placeholder, part to define)",
  options = {
    { key = "rows", label = "Rows", values = rowValues },
    { key = "ways", label = "Ways per row", values = colValues },
    { key = "pitch", label = "Pitch (mm)", values = pitches },
    { key = "gender", label = "Contacts", values = { { value = "P", label = "Pins" }, { value = "S", label = "Sockets" } } },
    { key = "naming", label = "Cavity names", values = { { value = "N", label = "1, 2, 3 ..." },
                                                          { value = "A", label = "A1, A2 ... B1, B2 ..." } } },
  },
  examples = { "GEN-CONN-1X4-2.54-P", "GEN-CONN-2X8-2.54-S", "GEN-CONN-3X10-2.00-P-A", "GEN-CONN-1X2-5.08-S" },

  decode = function(pn)
    local rows, ways, pitch, gender, a = string.match(pn, "^GEN%-CONN%-(%d)X(%d+)%-([%d%.]+)%-([PS])(%-?A?)$")
    if not rows or not pitchSet[pitch] or (a ~= "" and a ~= "-A") then return nil end
    if tonumber(rows) < 1 or tonumber(rows) > 4 or tonumber(ways) < 1 or tonumber(ways) > 40 then return nil end
    if tostring(tonumber(ways)) ~= ways then return nil end  -- no leading zeros: one part number per part
    return { rows = rows, ways = ways, pitch = pitch, gender = gender, naming = a == "-A" and "A" or "N" }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = function(o)
    local rows, cols = check(o)
    local pitch = tonumber(o.pitch)
    local mirror = (o.gender == "S") and -1 or 1
    local cavities = {}
    for r = 1, rows do
      local y = ((rows + 1) / 2 - r) * pitch
      for c = 1, cols do
        local x = (c - (cols + 1) / 2) * pitch * mirror
        local name = o.naming == "A" and (string.sub(letters, r, r) .. c) or tostring((r - 1) * cols + c)
        cavities[#cavities + 1] = { name = name, x = round3(x), y = round3(y) }
      end
    end
    local n = rows * cols
    local w, h = round3(cols * pitch + 4), round3(rows * pitch + 4)
    return {
      mpn = partNumber(o),
      description = string.format("Generic connector %d-way (%d x %d), %s mm pitch, %s contacts - TO DEFINE", n, rows,
        cols, o.pitch, o.gender == "P" and "pin" or "socket"),
      attributes = { contacts = n, generic = true },
      connector = {
        gender = (o.gender == "P") and "pin" or "socket",
        face = { shape = "rectangular", width = w, height = h },
        cavities = cavities,
        body = { { type = "box", x = 0, y = 0, z = 7.5, w = w, h = h, d = 15 } },
      },
    }
  end,
}
