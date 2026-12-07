-- SPDX-License-Identifier: Apache-2.0
-- SCSI connectors, physical only (no SCSI pin names): the families of parallel SCSI cables (SPEC LIB-08f, LIB-13).
--
-- Part number: GEN-SCSI-<family>-<P|S>
--   C50        50-way "Centronics" (micro ribbon), contacts on .085" (2.16 mm), SCSI-1 external
--   C50-IDC    the same for 1.27 mm flat cable
--   HD50       50-way high density (half pitch, D-shaped ribbon), .050" (1.27 mm), SCSI-2 external
--   HD50-IDC   the same for 0.635 mm flat cable
--   HD68       68-way high density, .050" (1.27 mm), SCSI-3 (P cable), internal and external
--   HD68-IDC   the same for 0.635 mm flat cable (internal)
--   VHDCI68    68-way very high density (VHDCI), 0.8 mm (SFF-8441)
--   P / S      pin (plug) / socket contacts
--   GEN-SCSI-HD68-P, GEN-SCSI-C50-S, GEN-SCSI-HD50-IDC-S
-- The 25-way SCSI connector (Apple, Zip) is the D-Sub DB-25 (dsub.lua); the internal 50-way is the two-row 2.54 mm
-- IDC socket GEN-IDC-2X25-2.54-S (idc_header.lua).
--
-- Contacts: two rows, row 1 numbered 1..n/2 left to right on the pin face, row 2 n/2+1..n; the socket is the mirror
-- image. Flat cable (IDC) conductors alternate between the rows: conductor 1 on contact 1, 2 on n/2+1, 3 on 2 ...
-- Contact counts and pitches are those of the families; the row spacing, the row stagger, the shell outline and the
-- body envelope are typical: TO VERIFY against the connector drawing (the SPI standards and SFF-8441 are not free).
-- A default model (attribute default_model); no SCSI signal names (the connectors are used for any signals).

local families = {
  --          ways  pitch  row gap  stagger  face w x h       idc cable pitch   fastening
  C50      = { n = 50, p = 2.16, row = 1.6, stagger = false, w = 64.0, h = 13.0, idc = nil,   fasten = "bail" },
  ["C50-IDC"] = { n = 50, p = 2.16, row = 1.6, stagger = false, w = 64.0, h = 13.0, idc = 1.27, fasten = "bail", base = "C50" },
  HD50     = { n = 50, p = 1.27, row = 1.27, stagger = true, w = 35.0, h = 9.5,  idc = nil,   fasten = "latch" },
  ["HD50-IDC"] = { n = 50, p = 1.27, row = 1.27, stagger = true, w = 35.0, h = 9.5, idc = 0.635, fasten = "latch", base = "HD50" },
  HD68     = { n = 68, p = 1.27, row = 1.27, stagger = true, w = 47.0, h = 9.5,  idc = nil,   fasten = "jackscrew" },
  ["HD68-IDC"] = { n = 68, p = 1.27, row = 1.27, stagger = true, w = 47.0, h = 9.5, idc = 0.635, fasten = "jackscrew", base = "HD68" },
  VHDCI68  = { n = 68, p = 0.8,  row = 1.0,  stagger = true, w = 32.0, h = 8.0,  idc = nil,   fasten = "jackscrew" },
}
local order = { "C50", "C50-IDC", "HD50", "HD50-IDC", "HD68", "HD68-IDC", "VHDCI68" }
local labels = {
  C50 = "Centronics 50 (SCSI-1)", ["C50-IDC"] = "Centronics 50, IDC", HD50 = "HD 50 (SCSI-2)", ["HD50-IDC"] = "HD 50, IDC",
  HD68 = "HD 68 (SCSI-3)", ["HD68-IDC"] = "HD 68, IDC", VHDCI68 = "VHDCI 68",
}

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

local function check(o)
  if not families[o.family] or (o.gender ~= "P" and o.gender ~= "S") then error("invalid options", 3) end
end

local function partNumber(o)
  return "GEN-SCSI-" .. o.family .. "-" .. o.gender
end

local function build(o)
  check(o)
  local f = families[o.family]
  local half = f.n // 2
  local mirror = (o.gender == "S") and -1 or 1
  local cavities = {}
  for k = 1, f.n do
    local row = (k <= half) and 1 or 2
    local i = (row == 1) and k or k - half
    local x = (i - (half + 1) / 2) * f.p
    if row == 2 and f.stagger then x = x + f.p / 2 end
    cavities[k] = { name = tostring(k), x = round3((x - (f.stagger and f.p / 4 or 0)) * mirror),
                    y = round3((row == 1) and f.row / 2 or -f.row / 2) }
  end
  local attributes = {
    default_model = true,
    contacts = f.n,
    fastening = f.fasten,
    to_verify = "row spacing, stagger, shell outline and body envelope are typical: TO VERIFY against the connector drawing",
  }
  if f.idc then
    local map = {}
    for i = 1, half do
      map[#map + 1] = tostring(i)
      map[#map + 1] = tostring(half + i)
    end
    attributes.termination = "idc"
    attributes.cable_pitch_mm = f.idc
    attributes.conductor_map = map
    attributes.exit_point = { 0, round3((f.h + 1) / 2), 20.0 }  -- the flat cable across the rear, out at the side
    attributes.exit_dir = { 0, 1, 0 }
  end
  return {
    mpn = partNumber(o),
    description = string.format("SCSI connector, %s, %d ways, %s contacts", labels[o.family], f.n, o.gender == "P" and "pin" or "socket"),
    attributes = attributes,
    connector = {
      gender = (o.gender == "P") and "pin" or "socket",
      shell = f.base or o.family,
      face = { shape = o.family:sub(1, 1) == "C" and "rectangular" or "dsub", width = f.w, height = f.h },
      cavities = cavities,
      body = {
        { type = "box", x = 0, y = 0, z = 3.5, w = round3(f.w - 4), h = round3(f.h - 3), d = 7.0 },           -- shell
        { type = "box", x = 0, y = 0, z = 7.5, w = round3(f.w + 6), h = round3(f.h + 2), d = 1.0 },           -- flange
        { type = "box", x = 0, y = 0, z = 14.0, w = round3(f.w), h = round3(f.h + 1), d = 12.0 },             -- rear
      },
    },
  }
end

local familyValues = {}
for _, k in ipairs(order) do familyValues[#familyValues + 1] = { value = k, label = labels[k] } end

return {
  id = "scsi",
  family = "SCSI",
  kind = "connector",
  manufacturer = "Generic",
  description = "SCSI connectors (physical only): Centronics 50, HD 50, HD 68, VHDCI 68, with IDC versions",
  options = {
    { key = "family", label = "Connector", values = familyValues },
    { key = "gender", label = "Contacts", values = { { value = "P", label = "Pins" }, { value = "S", label = "Sockets" } } },
  },
  examples = { "GEN-SCSI-C50-S", "GEN-SCSI-HD50-P", "GEN-SCSI-HD68-P", "GEN-SCSI-HD68-IDC-S", "GEN-SCSI-VHDCI68-P", "GEN-SCSI-C50-IDC-P" },

  decode = function(pn)
    local family, gender = string.match(pn, "^GEN%-SCSI%-([%w%-]+)%-([PS])$")
    if not family or not families[family] then return nil end
    return { family = family, gender = gender }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
