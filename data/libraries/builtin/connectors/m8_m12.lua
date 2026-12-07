-- SPDX-License-Identifier: Apache-2.0
-- Circular M8 and M12 cable connectors with screw coupling (SPEC LIB-08f, LIB-13).
--
-- Part number: GEN-<type>-<P|S>-<S|A>
--   type   M8-A3, M8-A4, M8-A6, M8-A8, M12-A3, M12-A4, M12-A5, M12-A8, M12-A12, M12-B5, M12-D4, M12-X8
--          (size, coding and number of contacts)
--   P / S  pin (male) / socket (female) contacts
--   S / A  straight / angled (90 degrees) cable outlet
--   GEN-M12-A4-S-S    M12 A-coded 4-pole socket, straight
--   GEN-M12-D4-P-A    M12 D-coded 4-pole plug, angled
--
-- References: IEC 61076-2-104 (M8), IEC 61076-2-101 (M12 A, B, D), IEC 61076-2-109 (M12 X); these standards are not
-- free and were not consulted. The contact positions here are a generic layout (outer contacts equally spaced on a
-- circle, the last contact in the centre where the family has one; three-pole types use contacts 1, 3 and 4), and the
-- body envelope is typical: TO VERIFY against the drawing of the connector used. The coding is the attribute
-- `polarization`: mates must have the same (CHK-05).

local types = {
  ["M8-A3"] = { size = 8, coding = "A", n = 3 },   ["M8-A4"] = { size = 8, coding = "A", n = 4 },
  ["M8-A6"] = { size = 8, coding = "A", n = 6 },   ["M8-A8"] = { size = 8, coding = "A", n = 8 },
  ["M12-A3"] = { size = 12, coding = "A", n = 3 }, ["M12-A4"] = { size = 12, coding = "A", n = 4 },
  ["M12-A5"] = { size = 12, coding = "A", n = 5 }, ["M12-A8"] = { size = 12, coding = "A", n = 8 },
  ["M12-A12"] = { size = 12, coding = "A", n = 12 }, ["M12-B5"] = { size = 12, coding = "B", n = 5 },
  ["M12-D4"] = { size = 12, coding = "D", n = 4 }, ["M12-X8"] = { size = 12, coding = "X", n = 8 },
}
local order = { "M8-A3", "M8-A4", "M8-A6", "M8-A8", "M12-A3", "M12-A4", "M12-A5", "M12-A8", "M12-A12", "M12-B5", "M12-D4", "M12-X8" }

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

local function check(o)
  if not types[o.type] or (o.gender ~= "P" and o.gender ~= "S") or (o.outlet ~= "S" and o.outlet ~= "A") then error("invalid options", 3) end
end

local function partNumber(o)
  return "GEN-" .. o.type .. "-" .. o.gender .. "-" .. o.outlet
end

local function build(o)
  check(o)
  local t = types[o.type]
  local mirror = (o.gender == "S") and -1 or 1
  local r = t.size == 12 and 2.5 or 1.6
  local names, positions = {}, {}
  if t.n == 3 then
    -- the four-pole positions without contact 2
    for _, k in ipairs({ 1, 3, 4 }) do names[#names + 1] = k; positions[#positions + 1] = k end
  end
  local outer = (t.n == 5 or t.n == 8 or t.n == 12) and t.n - 1 or (t.n == 3 and 4 or t.n)
  local cavities = {}
  local function place(name, slot)
    local a = math.rad(45 - (slot - 1) * 360 / outer)
    cavities[#cavities + 1] = { name = tostring(name), x = round3(r * math.cos(a) * mirror), y = round3(r * math.sin(a)) }
  end
  if t.n == 3 then
    for i = 1, 3 do place(names[i], positions[i]) end
  else
    for k = 1, outer do place(k, k) end
    if outer < t.n then cavities[#cavities + 1] = { name = tostring(t.n), x = 0, y = 0 } end
  end
  local nut = t.size == 12 and 20.0 or 10.0
  local angled = o.outlet == "A"
  local body = {
    { type = "cylinder", x = 0, y = 0, z = 0, diameter = nut, length = t.size == 12 and 14.0 or 10.0 },       -- coupling nut
    { type = "cylinder", x = 0, y = 0, z = t.size == 12 and 14.0 or 10.0, diameter = nut - 4, length = angled and 12.0 or 26.0 },
  }
  local attributes = {
    default_model = true,
    contacts = t.n,
    coding = t.coding,
    polarization = t.coding,
    thread = "M" .. t.size .. "x" .. (t.size == 12 and "1" or "0.5"),
    to_verify = "contact positions and body envelope are generic: TO VERIFY against the connector drawing",
  }
  if angled then
    local z = (t.size == 12 and 14.0 or 10.0) + 6.0
    body[#body + 1] = { type = "cylinder", x = 0, y = 0, z = z, diameter = nut - 6, length = 20.0, axis = { 0, 1, 0 } }
    attributes.exit_point = { 0, 20.0, z }
    attributes.exit_dir = { 0, 1, 0 }
  end
  return {
    mpn = partNumber(o),
    description = string.format("M%d %s-coded %d-pole %s, %s cable outlet", t.size, t.coding, t.n,
      o.gender == "P" and "plug (pins)" or "socket", angled and "angled" or "straight"),
    attributes = attributes,
    connector = {
      gender = (o.gender == "P") and "pin" or "socket",
      shell = "M" .. t.size,
      face = { shape = "circular", width = t.size, height = t.size },
      cavities = cavities,
      body = body,
    },
  }
end

local typeValues = {}
for _, k in ipairs(order) do typeValues[#typeValues + 1] = { value = k, label = k } end

return {
  id = "m8_m12",
  family = "M8/M12",
  kind = "connector",
  manufacturer = "Generic",
  description = "Circular M8 and M12 cable connectors, A/B/D/X coding, straight or angled",
  options = {
    { key = "type", label = "Size, coding, poles", values = typeValues },
    { key = "gender", label = "Contacts", values = { { value = "P", label = "Pins (plug)" }, { value = "S", label = "Sockets" } } },
    { key = "outlet", label = "Cable outlet", values = { { value = "S", label = "Straight" }, { value = "A", label = "Angled" } } },
  },
  examples = { "GEN-M12-A4-S-S", "GEN-M12-A5-P-A", "GEN-M12-D4-P-S", "GEN-M12-X8-S-S", "GEN-M8-A3-S-S", "GEN-M12-A12-P-S" },

  decode = function(pn)
    local t, gender, outlet = string.match(pn, "^GEN%-(M%d+%-%u%d+)%-([PS])%-([SA])$")
    if not t or not types[t] then return nil end
    return { type = t, gender = gender, outlet = outlet }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = build,
}
