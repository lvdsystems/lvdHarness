-- SPDX-License-Identifier: Apache-2.0
-- Generic D-Sub backshells (hoods), shells E, A, B, C and D (SPEC LIB-13, R3D-11, CHK-12).
--
-- Part number: GEN-DHOOD-<shell>-<exit>-<material>-<fastening>
--   exit       S (straight), 45T / 45L / 45R (45 degrees towards the key side, left, right), 90T / 90L / 90R
--   material   P (plastic), M (metal), X (metallised plastic); M and X are EMI hoods
--   fastening  JS (jackscrews), TS (thumbscrews), LT (latch)
--   GEN-DHOOD-E-S-P-JS     shell E, straight, plastic, jackscrews (for DE-9, DE-15 HD)
--   GEN-DHOOD-B-90T-M-TS   shell B, cable exit at 90 degrees towards the key side, metal, thumbscrews
--
-- A default model (attribute default_model): no manufacturer part. It fits the D-Sub connectors of the same shell,
-- standard and high density. The envelope (lengths, height, cable entry range, wire allowance) is typical of
-- commercial hoods: TO VERIFY against the drawing of the hood used. Jackscrew thread 4-40 UNC (common for D-Sub;
-- metric M3 hoods exist). Connector frame as in dsub.lua: mating face at z = 0, flange rear face at about z = 7 (front
-- projection G plus the flange, MIL-DTL-24308/2T and /4P), x and y as
-- in the face view (key side, the wide side of the D, up).

-- Flange width per shell (dsub.lua) and the hood height.
local flange = { E = 30.81, A = 39.14, B = 53.04, C = 69.32, D = 66.93 }
local height = { E = 15.5, A = 15.5, B = 15.5, C = 15.5, D = 18.5 }
-- Cable entry range of the strain relief clamp, mm (typical: TO VERIFY).
local entry = { E = { 3.0, 6.5 }, A = { 4.0, 8.5 }, B = { 5.0, 10.5 }, C = { 6.0, 12.5 }, D = { 6.0, 12.5 } }
-- Hood length behind the flange, per exit (typical: TO VERIFY).
local length = { S = 32.0, ["45"] = 28.0, ["90"] = 24.0 }
local shellOrder = { "E", "A", "B", "C", "D" }
local exits = { "S", "45T", "45L", "45R", "90T", "90L", "90R" }
local materials = { P = "plastic", M = "metal", X = "metallised plastic" }
local fastenings = { JS = "jackscrew", TS = "thumbscrew", LT = "slide_latch" }
local kFlangeRear = 7.0
local kTube = 8.0  -- length of the cable entry sleeve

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
  if not flange[o.shell] or not isOneOf(o.exit, exits) or not materials[o.material] or not fastenings[o.fastening] then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "GEN-DHOOD-" .. o.shell .. "-" .. o.exit .. "-" .. o.material .. "-" .. o.fastening
end

-- Direction of the cable exit in the connector frame.
local function exitDirection(exit)
  local angle, side = string.match(exit, "^(%d+)([TLR])$")
  if not angle then return 0, 0, 1 end
  local across = { T = { 0, 1 }, L = { -1, 0 }, R = { 1, 0 } }
  local a = math.rad(tonumber(angle))
  return across[side][1] * math.sin(a), across[side][2] * math.sin(a), math.cos(a)
end

local function build(o)
  check(o)
  local w, h = flange[o.shell], height[o.shell]
  local kind = string.match(o.exit, "^(%d+)") or "S"
  local L = length[kind]
  local dx, dy, dz = exitDirection(o.exit)
  local lo, hi = entry[o.shell][1], entry[o.shell][2]
  local tubeD = hi + 3.0
  -- The sleeve starts on the hood surface the cable leaves through: the rear face for straight, the side for 90,
  -- the rear edge towards the side for 45.
  local sx, sy, sz
  if kind == "S" then
    sx, sy, sz = 0, 0, kFlangeRear + L
  elseif kind == "90" then
    sx, sy, sz = dx * w / 2, dy * h / 2, kFlangeRear + L / 2
  else
    sx, sy, sz = dx * w / 4, dy * h / 4, kFlangeRear + L
  end
  local ex, ey, ez = sx + dx * kTube, sy + dy * kTube, sz + dz * kTube
  local body = {
    { type = "box", x = 0, y = 0, z = round3(kFlangeRear + L / 2), w = round3(w), h = round3(h), d = round3(L) },
    { type = "cylinder", x = round3(sx), y = round3(sy), z = round3(sz), diameter = round3(tubeD), length = kTube,
      axis = { round3(dx), round3(dy), round3(dz) } },
  }
  local exitText = kind == "S" and "straight cable exit"
    or string.format("%s degree cable exit towards the %s", kind,
      ({ T = "key side", L = "left", R = "right" })[string.sub(o.exit, -1)])
  return {
    mpn = partNumber(o),
    description = string.format("D-Sub backshell, shell %s, %s, %s, %ss", o.shell, exitText, materials[o.material],
      fastenings[o.fastening] == "slide_latch" and "latche" or fastenings[o.fastening]),
    attributes = {
      default_model = true,
      for_family = "D-Sub",
      shell = o.shell,
      exit = kind == "S" and "straight" or kind,
      material = materials[o.material],
      emi = o.material ~= "P",
      fastening = fastenings[o.fastening],
      thread = o.fastening ~= "LT" and "4-40 UNC" or nil,
      strain_relief = "clamp",
      cable_entry_min_mm = lo,
      cable_entry_mm = hi,
      wire_allowance_mm = L,
      exit_point = { round3(ex), round3(ey), round3(ez) },
      exit_dir = { round3(dx), round3(dy), round3(dz) },
      to_verify = "lengths, height, cable entry range and wire allowance are typical: TO VERIFY against the hood drawing",
    },
    body = body,
  }
end

local shellValues = {}
for _, s in ipairs(shellOrder) do shellValues[#shellValues + 1] = { value = s, label = "Shell " .. s } end
local exitValues = {}
for _, e in ipairs(exits) do exitValues[#exitValues + 1] = { value = e, label = e == "S" and "Straight" or e } end

return {
  id = "dsub_hood",
  family = "D-Sub backshell",
  kind = "backshell",
  manufacturer = "Generic",
  description = "Generic D-Sub backshell: straight, 45 or 90 degree exit, plastic or metal, shells E to D",
  options = {
    { key = "shell", label = "Shell size", values = shellValues },
    { key = "exit", label = "Cable exit", values = exitValues },
    { key = "material", label = "Material", values = { { value = "P", label = "Plastic" }, { value = "M", label = "Metal (EMI)" },
                                                      { value = "X", label = "Metallised plastic (EMI)" } } },
    { key = "fastening", label = "Fastening", values = { { value = "JS", label = "Jackscrews" }, { value = "TS", label = "Thumbscrews" },
                                                        { value = "LT", label = "Latch" } } },
  },
  examples = { "GEN-DHOOD-E-S-P-JS", "GEN-DHOOD-A-45T-M-TS", "GEN-DHOOD-B-90T-M-JS", "GEN-DHOOD-C-90L-X-LT", "GEN-DHOOD-D-S-M-TS" },

  decode = function(pn)
    local shell, exit, material, fastening = string.match(pn, "^GEN%-DHOOD%-([EABCD])%-(%w+)%-([PMX])%-(%u%u)$")
    if not shell or not isOneOf(exit, exits) or not fastenings[fastening] then return nil end
    return { shell = shell, exit = exit, material = material, fastening = fastening }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
