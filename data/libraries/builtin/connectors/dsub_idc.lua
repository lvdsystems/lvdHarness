-- SPDX-License-Identifier: Apache-2.0
-- D-Sub connectors with insulation displacement contacts for flat cable (SPEC NET-23, LIB-08b, LIB-13).
--
-- Part number: D<shell>-<contacts><P|S>-IDC      DE-9S-IDC, DA-15P-IDC, DB-25S-IDC, DC-37P-IDC
--
-- MIL-DTL-24308/27E w/Amendment 2 (socket contacts) and /28E w/Amendment 2 (pin contacts): shell sizes 1..4
-- (E, A, B, C), standard density insert arrangements A-1-1..A-4-1 of MIL-DTL-24308, flat cable with 28 AWG round
-- conductors on .050" (1.27 mm) centres; flange L x .494", D shell P x .311" projecting .243", height .510" max.
-- Cavity layout as dsub.lua (MIL-DTL-24308K appendix A: .109" pitch, .112" rows).
-- Conductor order: alternately the two rows, conductor 1 on contact 1, 2 on the first contact of row 2, 3 on
-- contact 2 ... (DE-9: 1 6 2 7 3 8 4 9 5; DB-25: 1 14 2 15 ...): the industry convention, not stated in the
-- specification sheets: TO VERIFY against the connector used.

local inch = 25.4
local shells = {
  --       rows        L (flange)  P (D shell)
  E = { rows = { 5, 4 },   flange = 1.213, dshell = .643 },
  A = { rows = { 8, 7 },   flange = 1.541, dshell = .971 },
  B = { rows = { 13, 12 }, flange = 2.088, dshell = 1.511 },
  C = { rows = { 19, 18 }, flange = 2.729, dshell = 2.159 },
}
local shellOrder = { "E", "A", "B", "C" }
local pitch, rowPitch = .109 * inch, .112 * inch

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

local function total(s) return shells[s].rows[1] + shells[s].rows[2] end

local function check(o)
  if not shells[o.shell] or (o.gender ~= "P" and o.gender ~= "S") then error("invalid options", 3) end
end

local function partNumber(o)
  return "D" .. o.shell .. "-" .. total(o.shell) .. o.gender .. "-IDC"
end

local function build(o)
  check(o)
  local s = shells[o.shell]
  local mirror = (o.gender == "S") and -1 or 1
  local cavities, number = {}, 0
  for r, count in ipairs(s.rows) do
    local y = (r == 1) and rowPitch / 2 or -rowPitch / 2
    for i = 1, count do
      number = number + 1
      cavities[#cavities + 1] = { name = tostring(number), x = round3((i - (count + 1) / 2) * pitch * mirror), y = round3(y),
                                  size = "20" }
    end
  end
  local map, a, b = {}, s.rows[1], s.rows[2]
  for i = 1, a do
    map[#map + 1] = tostring(i)
    if i <= b then map[#map + 1] = tostring(a + i) end
  end
  local fw, fh = s.flange * inch, .494 * inch
  return {
    mpn = partNumber(o),
    description = string.format("D-Sub %d-way, shell %s, %s contacts, IDC for 1.27 mm flat cable", number, o.shell,
      o.gender == "P" and "pin" or "socket"),
    attributes = {
      default_model = true,
      contacts = number,
      density = "standard",
      termination = "idc",
      cable_pitch_mm = 1.27,
      cable_awg = 28,
      conductor_map = map,
      exit_point = { 0, round3(fh / 2), round3(.243 * inch + 1.0 + 7.0) },  -- across the rear, out at the side (R3D-11)
      exit_dir = { 0, 1, 0 },
      to_verify = "conductor order (alternate rows) is the industry convention, not in MIL-DTL-24308/27 and /28",
    },
    connector = {
      gender = (o.gender == "P") and "pin" or "socket",
      shell = o.shell,
      face = { shape = "dsub", width = round3(fw), height = round3(fh) },
      cavities = cavities,
      body = {
        { type = "box", x = 0, y = 0, z = round3(.243 * inch / 2), w = round3(s.dshell * inch), h = round3(.311 * inch), d = round3(.243 * inch) },
        { type = "box", x = 0, y = 0, z = round3(.243 * inch + 0.5), w = round3(fw), h = round3(fh), d = 1.0 },
        { type = "box", x = 0, y = 0, z = round3(.243 * inch + 1.0 + 3.5), w = round3(fw - 6.0), h = round3(.510 * inch), d = 7.0 },
      },
    },
  }
end

local shellValues = {}
for _, s in ipairs(shellOrder) do shellValues[#shellValues + 1] = { value = s, label = string.format("Shell %s (%d)", s, total(s)) } end

return {
  id = "dsub_idc",
  family = "D-Sub",
  kind = "connector",
  manufacturer = "Generic",
  description = "D-Sub with IDC contacts for 1.27 mm flat cable, shells E to C (MIL-DTL-24308/27, /28)",
  options = {
    { key = "shell", label = "Shell size", values = shellValues },
    { key = "gender", label = "Contacts", values = { { value = "P", label = "Pins" }, { value = "S", label = "Sockets" } } },
  },
  examples = { "DE-9S-IDC", "DA-15P-IDC", "DB-25S-IDC", "DC-37P-IDC" },

  decode = function(pn)
    local shell, n, gender = string.match(pn, "^D([EABC])%-(%d+)([PS])%-IDC$")
    if not shell or tonumber(n) ~= total(shell) then return nil end
    return { shell = shell, gender = gender }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
