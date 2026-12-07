-- SPDX-License-Identifier: Apache-2.0
-- Generic multi-core cable, PVC jacket, unshielded or with an overall braid (SPEC LIB-09, LIB-13).
--
-- Part number: GEN-MC-<cores>X<cross-section>[-S]
--   cores          2 to 25
--   cross-section  0.14 to 2.5 mm2 per core
--   -S             overall shield (braid)
--   GEN-MC-4X0.5       4 x 0.5 mm2, unshielded
--   GEN-MC-12X0.25-S   12 x 0.25 mm2, shielded
--
-- Core colours: DIN 47100 sequence (white, brown, green, yellow, grey, pink, blue, red, black, violet, then two-colour
-- cores). A default model (attribute default_model): the outer diameter (core insulation 0.25 mm on fine cores, more
-- on larger ones, a 0.8 mm jacket, a 0.4 mm braid) and the minimum bend radius are estimates: TO VERIFY against the
-- data sheet of the cable used.

local din47100 = { "WH", "BN", "GN", "YE", "GY", "PK", "BU", "RD", "BK", "VT", "GY/PK", "RD/BU", "WH/GN", "BN/GN", "WH/YE",
                   "YE/BN", "WH/GY", "GY/BN", "WH/PK", "PK/BN", "WH/BU", "BN/BU", "WH/RD", "BN/RD", "WH/BK" }
local coreCounts = { "2", "3", "4", "5", "6", "7", "8", "10", "12", "14", "16", "18", "20", "25" }
local areas = { "0.14", "0.25", "0.34", "0.5", "0.75", "1", "1.5", "2.5" }
-- Lay-up factor: diameter of the bundle of n round cores, in core diameters (common cabling tables, rounded).
local layup = { [2] = 2.0, [3] = 2.16, [4] = 2.42, [5] = 2.7, [6] = 3.0, [7] = 3.0, [8] = 3.45, [10] = 4.0, [12] = 4.16,
                [14] = 4.41, [16] = 4.7, [18] = 5.0, [20] = 5.33, [25] = 6.0 }

local function round2(v) return math.floor(v * 100 + 0.5) / 100 end

local function isOneOf(v, list)
  for _, x in ipairs(list) do if x == v then return true end end
  return false
end

local function check(o)
  if not isOneOf(o.cores, coreCounts) or not isOneOf(o.area, areas) or (o.shield ~= "U" and o.shield ~= "S") then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "GEN-MC-" .. o.cores .. "X" .. o.area .. (o.shield == "S" and "-S" or "")
end

local function build(o)
  check(o)
  local n, a = tonumber(o.cores), tonumber(o.area)
  local dc = 1.15 * math.sqrt(4 * a / math.pi)              -- stranded conductor
  local wall = a <= 0.5 and 0.25 or (a <= 1 and 0.3 or 0.4)
  local core = dc + 2 * wall
  local od = layup[n] * core + 2 * 0.8 + (o.shield == "S" and 0.8 or 0)
  local colors = {}
  for k = 1, n do colors[k] = din47100[k] end
  return {
    mpn = partNumber(o),
    description = string.format("Multi-core cable %d x %s mm2, PVC%s", n, o.area, o.shield == "S" and ", braid shield" or ""),
    attributes = {
      default_model = true,
      conductors = n,
      area_mm2 = a,
      core_colors = colors,
      shield = o.shield == "S",
      jacket = "PVC",
      od_mm = round2(od),
      min_bend_ratio = 10,
      to_verify = "outer diameter and minimum bend radius are estimates: TO VERIFY against the cable data sheet",
    },
  }
end

local function values(list, suffix)
  local out = {}
  for _, v in ipairs(list) do out[#out + 1] = { value = v, label = v .. (suffix or "") } end
  return out
end

return {
  id = "generic_multicore",
  family = "Multi-core cable",
  kind = "cable",
  manufacturer = "Generic",
  description = "Generic multi-core cable, 2 to 25 cores of 0.14 to 2.5 mm2, DIN 47100 colours, shielded or not",
  options = {
    { key = "cores", label = "Cores", values = values(coreCounts) },
    { key = "area", label = "Cross-section", values = values(areas, " mm2") },
    { key = "shield", label = "Shield", values = { { value = "U", label = "Unshielded" }, { value = "S", label = "Braid shield" } } },
  },
  examples = { "GEN-MC-2X0.5", "GEN-MC-4X0.5", "GEN-MC-12X0.25-S", "GEN-MC-25X0.14-S", "GEN-MC-3X1.5" },

  decode = function(pn)
    local cores, area, s = string.match(pn, "^GEN%-MC%-(%d+)X([%d%.]+)(%-?S?)$")
    if not cores or not isOneOf(cores, coreCounts) or not isOneOf(area, areas) then return nil end
    if s ~= "" and s ~= "-S" then return nil end
    return { cores = cores, area = area, shield = (s == "-S") and "S" or "U" }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
