-- SPDX-License-Identifier: Apache-2.0
-- Generic backshells (hoods) for the SCSI connectors of scsi.lua (SPEC LIB-13, R3D-11, CHK-12).
--
-- Part number: GEN-SHOOD-<shell>-<exit>-<material>
--   shell      C50, HD50, HD68, VHDCI68 (the IDC versions take the hood of their family)
--   exit       S (straight), 90T / 90L / 90R (90 degrees towards the key side, left, right)
--   material   P (plastic), M (metal, EMI)
--   GEN-SHOOD-HD68-S-M     straight metal hood for HD 68
--
-- A default model: the envelope, cable entry range and wire allowance are typical: TO VERIFY. The fastening is that
-- of the family (bail clips for Centronics, latches for HD 50, jackscrews for HD 68 and VHDCI). Connector frame as in
-- scsi.lua: mating face at z = 0, flange rear face at about z = 8.

local shells = {
  --          width  height  cable entry      fastening
  C50     = { w = 64.0, h = 16.0, entry = { 6.0, 12.0 }, fasten = "bail" },
  HD50    = { w = 37.0, h = 14.0, entry = { 5.0, 10.0 }, fasten = "latch" },
  HD68    = { w = 49.0, h = 14.0, entry = { 6.0, 11.0 }, fasten = "jackscrew" },
  VHDCI68 = { w = 34.0, h = 12.0, entry = { 5.0, 9.0 },  fasten = "jackscrew" },
}
local shellOrder = { "C50", "HD50", "HD68", "VHDCI68" }
local exits = { "S", "90T", "90L", "90R" }
local materials = { P = "plastic", M = "metal" }
local kFlangeRear = 8.0
local kTube = 8.0

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

local function isOneOf(v, list)
  for _, x in ipairs(list) do if x == v then return true end end
  return false
end

local function check(o)
  if not shells[o.shell] or not isOneOf(o.exit, exits) or not materials[o.material] then error("invalid options", 3) end
end

local function partNumber(o)
  return "GEN-SHOOD-" .. o.shell .. "-" .. o.exit .. "-" .. o.material
end

local function build(o)
  check(o)
  local s = shells[o.shell]
  local straight = o.exit == "S"
  local L = straight and 30.0 or 24.0
  local dx, dy, dz = 0, 0, 1
  if not straight then
    local side = string.sub(o.exit, -1)
    dx, dy, dz = (side == "L" and -1 or side == "R" and 1 or 0), (side == "T" and 1 or 0), 0
  end
  local sx, sy, sz
  if straight then sx, sy, sz = 0, 0, kFlangeRear + L
  else sx, sy, sz = dx * s.w / 2, dy * s.h / 2, kFlangeRear + L / 2 end
  local tubeD = s.entry[2] + 3.0
  return {
    mpn = partNumber(o),
    description = string.format("SCSI backshell for %s, %s, %s", o.shell,
      straight and "straight cable exit" or ("90 degree cable exit towards the " .. ({ T = "key side", L = "left", R = "right" })[string.sub(o.exit, -1)]),
      materials[o.material]),
    attributes = {
      default_model = true,
      for_family = "SCSI",
      shell = o.shell,
      exit = straight and "straight" or "90",
      material = materials[o.material],
      emi = o.material == "M",
      fastening = s.fasten,
      strain_relief = "clamp",
      cable_entry_min_mm = s.entry[1],
      cable_entry_mm = s.entry[2],
      wire_allowance_mm = L,
      exit_point = { round3(sx + dx * kTube), round3(sy + dy * kTube), round3(sz + dz * kTube) },
      exit_dir = { dx, dy, dz },
      to_verify = "envelope, cable entry range and wire allowance are typical: TO VERIFY against the hood drawing",
    },
    body = {
      { type = "box", x = 0, y = 0, z = round3(kFlangeRear + L / 2), w = s.w, h = s.h, d = L },
      { type = "cylinder", x = round3(sx), y = round3(sy), z = round3(sz), diameter = round3(tubeD), length = kTube, axis = { dx, dy, dz } },
    },
  }
end

local shellValues = {}
for _, k in ipairs(shellOrder) do shellValues[#shellValues + 1] = { value = k, label = k } end
local exitValues = {}
for _, e in ipairs(exits) do exitValues[#exitValues + 1] = { value = e, label = e == "S" and "Straight" or e } end

return {
  id = "scsi_hood",
  family = "SCSI backshell",
  kind = "backshell",
  manufacturer = "Generic",
  description = "Generic SCSI backshell: straight or 90 degree exit, plastic or metal",
  options = {
    { key = "shell", label = "Connector", values = shellValues },
    { key = "exit", label = "Cable exit", values = exitValues },
    { key = "material", label = "Material", values = { { value = "P", label = "Plastic" }, { value = "M", label = "Metal (EMI)" } } },
  },
  examples = { "GEN-SHOOD-C50-S-P", "GEN-SHOOD-HD50-90T-M", "GEN-SHOOD-HD68-S-M", "GEN-SHOOD-VHDCI68-90L-M" },

  decode = function(pn)
    local shell, exit, material = string.match(pn, "^GEN%-SHOOD%-(%w+)%-(%w+)%-([PM])$")
    if not shell or not shells[shell] or not isOneOf(exit, exits) then return nil end
    return { shell = shell, exit = exit, material = material }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
