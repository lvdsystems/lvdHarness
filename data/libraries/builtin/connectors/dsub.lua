-- SPDX-License-Identifier: Apache-2.0
-- D-subminiature connectors, commercial standard density and high density, shells E, A, B, C and D
-- (SPEC LIB-08b).
--
-- Part numbers (common industry designation):
--   standard density  D<shell>-<contacts><gender>      DE-9P, DA-15S, DB-25P, DC-37S, DD-50P
--   high density      D<shell>-<contacts><gender>-HD   DE-15P-HD, DA-26S-HD, DB-44P-HD, DC-62S-HD, DD-78P-HD
-- P = pin contacts, S = socket contacts.
--
-- Cavity coordinates are mm in the mating-face view of the connector, origin at the insert centre, wide side of
-- the D up. Pin inserts number left to right, top row first; socket inserts are the mirror image.
--   standard density: 2.7686 mm (.109") contact pitch, 2.8448 mm (.112") row pitch
--   high density:     2.286 mm (.090") pitch for 15/26/44, 2.413 mm (.095") for 62/78; 1.9812 mm (.078") row pitch,
--                     2.0828 mm (.082") in the four-row 78
--                     (manufacturer catalogs, e.g. Amphenol and EDAC high-density tables)
-- High-density row stagger, verified against Amphenol Cables on Demand drawings (mating face, pin insert):
--   CN-DSUBHD15PN-000 rev. A3: row 2 half a pitch left of row 1, row 3 aligned with row 1; flange 30.8 x 12.6 mm,
--                              mounting holes 25.0 mm apart.
--   CN-DSUBHD44PN-000 rev. A2: row 2 half a pitch left of row 1; the short row 3 aligned with pins 1..14 of row 1
--                              (last position empty); flange 53.1 x 12.6 mm, mounting holes 47.0 mm apart.
-- Rule: a row as long as the one above alternates its offset, a row one contact shorter keeps it. HD 26 and 62 have
-- the same row structure as HD 44.
-- MIL-DTL-24308K (23 June 2022), appendix A: figure A-4 arrangement 2 (62 size 22D: rows 21/21/20, .095" pitch,
-- .078" rows) and figure A-5 arrangement 2 (78 size 22D: rows 20/19/20/19, .095" pitch, rows at +-.041" and
-- +-.123" from the centre, i.e. .082" = 2.083 mm apart); standard density .109" pitch, .112" rows (figures A-1..A-5).
-- Flanges and body: MIL-DTL-24308/2T w/Amendment 5 and /4P w/Amendment 4 (see the body below).

local standard = {
  E = { rows = { 5, 4 },        pitch = 2.7686, rowPitch = 2.8448 },
  A = { rows = { 8, 7 },        pitch = 2.7686, rowPitch = 2.8448 },
  B = { rows = { 13, 12 },      pitch = 2.7686, rowPitch = 2.8448 },
  C = { rows = { 19, 18 },      pitch = 2.7686, rowPitch = 2.8448 },
  D = { rows = { 17, 16, 17 },  pitch = 2.7686, rowPitch = 2.8448 },
}
local high = {
  E = { rows = { 5, 5, 5 },          pitch = 2.286, rowPitch = 1.9812 },
  A = { rows = { 9, 9, 8 },          pitch = 2.286, rowPitch = 1.9812 },
  B = { rows = { 15, 15, 14 },       pitch = 2.286, rowPitch = 1.9812 },
  C = { rows = { 21, 21, 20 },       pitch = 2.413, rowPitch = 1.9812 },
  D = { rows = { 20, 19, 20, 19 },   pitch = 2.413, rowPitch = 2.0828 },  -- .095" pitch, .082" rows (MIL-DTL-24308K)
}
-- Flange (mounting face) width and height in mm, per shell: dimensions A and E of MIL-DTL-24308/2T and /4P figure 1
-- (nominal, the middle of the tolerance; shell sizes 1..5 = E, A, B, C, D).
local flange = {
  E = { 30.81, 12.55 }, A = { 39.14, 12.55 }, B = { 53.04, 12.55 }, C = { 69.32, 12.55 }, D = { 66.93, 15.37 },
}
local shellOrder = { "E", "A", "B", "C", "D" }

-- Simplified 3D body (LIB-03, LIB-06) in the connector frame (mating face at z = 0, z towards the rear), from
-- MIL-DTL-24308/2T (receptacle, socket contacts) and /4P (plug, pin contacts), figure 1, nominal values:
--   D-shaped front shell B x D, projecting G in front of the flange; terminal side (rear) H x J;
--   rear insulator projection .375" maximum (note 3). Flange thickness 1 mm: TO VERIFY.
local inch = 25.4
local shellBody = {
  --        B socket, B pin, D socket, D pin, G socket, G pin, H, J  (inches)
  E = { .643, .666, .311, .329, .243, .2335, .759, .422 },
  A = { .971, .994, .311, .329, .243, .2335, 1.083, .422 },
  B = { 1.511, 1.534, .311, .329, .243, .230, 1.625, .422 },
  C = { 2.159, 2.182, .311, .329, .243, .230, 2.272, .422 },
  D = { 2.064, 2.079, .423, .441, .243, .230, 2.178, .534 },
}
local kFlange = 1.0
local kRear = .375 * inch

local function body(shell, gender)
  local fw, fh = flange[shell][1], flange[shell][2]
  local d = shellBody[shell]
  local pin = gender == "P"
  local bw, bh, g = (pin and d[2] or d[1]) * inch, (pin and d[4] or d[3]) * inch, (pin and d[6] or d[5]) * inch
  local hw, hh = d[7] * inch, d[8] * inch
  local r = function(v) return math.floor(v * 1000 + 0.5) / 1000 end
  return {
    { type = "box", x = 0, y = 0, z = r(g / 2), w = r(bw), h = r(bh), d = r(g) },
    { type = "box", x = 0, y = 0, z = r(g + kFlange / 2), w = fw, h = fh, d = kFlange },
    { type = "box", x = 0, y = 0, z = r(g + kFlange + kRear / 2), w = r(hw), h = r(hh), d = r(kRear) },
  }
end
local function total(rows)
  local n = 0
  for _, c in ipairs(rows) do n = n + c end
  return n
end

local function layout(density, shell)
  return (density == "HD" and high or standard)[shell]
end

local function partNumber(o)
  local s = "D" .. o.shell .. "-" .. total(layout(o.density, o.shell).rows) .. o.gender
  if o.density == "HD" then s = s .. "-HD" end
  return s
end

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

local shellValues = {}
for _, s in ipairs(shellOrder) do
  shellValues[#shellValues + 1] = { value = s, label = string.format("Shell %s (%d standard / %d high density)", s,
    total(standard[s].rows), total(high[s].rows)) }
end

local function check(o)
  if not standard[o.shell] or (o.gender ~= "P" and o.gender ~= "S") or (o.density ~= "SD" and o.density ~= "HD") then
    error("invalid options", 3)
  end
end

return {
  id = "dsub",
  family = "D-Sub",
  kind = "connector",
  manufacturer = "Generic",
  description = "D-subminiature, standard and high density, shells E to D (commercial)",
  options = {
    { key = "density", label = "Density", values = { { value = "SD", label = "Standard density" },
                                                     { value = "HD", label = "High density" } } },
    { key = "shell", label = "Shell size", values = shellValues },
    { key = "gender", label = "Contacts", values = { { value = "P", label = "Pins" }, { value = "S", label = "Sockets" } } },
  },
  examples = { "DE-9P", "DE-9S", "DA-15P", "DB-25S", "DC-37P", "DD-50S", "DE-15P-HD", "DA-26S-HD", "DB-44P-HD",
               "DC-62S-HD", "DD-78P-HD" },

  decode = function(pn)
    local shell, n, gender, hd = string.match(pn, "^D([EABCD])%-(%d+)([PS])(%-?H?D?)$")
    if not shell then return nil end
    local density
    if hd == "-HD" then density = "HD" elseif hd == "" then density = "SD" else return nil end
    if tonumber(n) ~= total(layout(density, shell).rows) then return nil end
    return { density = density, shell = shell, gender = gender }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = function(o)
    check(o)
    local l = layout(o.density, o.shell)
    local mirror = (o.gender == "S") and -1 or 1
    -- Row offsets on centred rows: a row as long as the one above alternates between half a pitch to the left
    -- and aligned (DE-15 HD: row 2 left, row 3 aligned with row 1); a row one contact shorter keeps the offset
    -- of the row above, which staggers it by itself.
    local offsets = { 0 }
    for r = 2, #l.rows do
      offsets[r] = offsets[r - 1]
      if l.rows[r] == l.rows[r - 1] then offsets[r] = (offsets[r - 1] == 0) and -l.pitch / 2 or 0 end
    end
    local minX, maxX = math.huge, -math.huge
    for r, count in ipairs(l.rows) do
      minX = math.min(minX, (1 - (count + 1) / 2) * l.pitch + offsets[r])
      maxX = math.max(maxX, (count - (count + 1) / 2) * l.pitch + offsets[r])
    end
    local centre = (minX + maxX) / 2
    local cavities, number = {}, 0
    local nRows = #l.rows
    for r, count in ipairs(l.rows) do
      local y = ((nRows + 1) / 2 - r) * l.rowPitch
      for i = 1, count do
        number = number + 1
        local x = ((i - (count + 1) / 2) * l.pitch + offsets[r] - centre) * mirror
        cavities[#cavities + 1] = { name = tostring(number), x = round3(x), y = round3(y),
                                    size = o.density == "HD" and "22" or "20", awg = o.density == "HD" and { 22, 28 } or { 20, 24 } }
      end
    end
    return {
      mpn = partNumber(o),
      description = string.format("D-Sub %d-way, shell %s, %s contacts, %s", number, o.shell,
        o.gender == "P" and "pin" or "socket", o.density == "HD" and "high density" or "standard density"),
      attributes = { contacts = number, density = o.density == "HD" and "high" or "standard", default_model = true },
      connector = {
        gender = (o.gender == "P") and "pin" or "socket",
        shell = o.shell,
        face = { shape = "dsub", width = flange[o.shell][1], height = flange[o.shell][2] },
        cavities = cavities,
        body = body(o.shell, o.gender),
      },
    }
  end,
}
