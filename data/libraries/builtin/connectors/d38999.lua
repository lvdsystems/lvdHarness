-- SPDX-License-Identifier: Apache-2.0
-- MIL-DTL-38999 Series III and IV circular connectors (SPEC LIB-08a).
--
-- Part number: D38999/<slash><class><shell code><arrangement><contact type><key>, e.g. D38999/26WA35PN
--   slash      20, 21, 23, 24, 25, 26, 27 (Series III); 40, 41, 42, 43, 44, 45, 46, 47, 48 (Series IV)
--   class      W F G T J M K S Z (environmental and fire-proof shells); N Y (hermetic)
--   shell      A..J = shell size 9..25
--   contact    P S (500 cycles), H J (1500 cycles), A B (insert less contacts), Y Z (hermetic with eyelet)
--   key        N (normal), A B C D E (alternate polarization)
-- Insert arrangements and contact positions come from MIL-STD-1560C w/Change 2 through the generated data file
-- d38999.data.lua (tools/extract_mil_std_1560.py); arrangements using MIL-DTL-27599 contact sizes are left out.
-- Contact positions are true position on the front face of the pin insert; the socket insert is the mirror image.
-- The face outline is the envelope of the contacts plus 1.5 mm: a drawing aid, not the shell geometry.

local data = GENERATOR_DATA or error("d38999.data.lua is missing")

local shellCode = { [9] = "A", [11] = "B", [13] = "C", [15] = "D", [17] = "E", [19] = "F", [21] = "G", [23] = "H", [25] = "J" }
local shellOf = {}
for size, code in pairs(shellCode) do shellOf[code] = size end

local slashes = {
  { "20", "III", "Wall mount receptacle" }, { "21", "III", "Box mount receptacle, hermetic" },
  { "23", "III", "Jam nut receptacle, hermetic" }, { "24", "III", "Jam nut receptacle" },
  { "25", "III", "Solder mount receptacle, hermetic" }, { "26", "III", "Plug" },
  { "27", "III", "Weld mount receptacle, hermetic" },
  { "40", "IV", "Wall mount receptacle" }, { "41", "IV", "Box mount receptacle, hermetic" },
  { "42", "IV", "Box mount receptacle" }, { "43", "IV", "Jam nut receptacle, hermetic" },
  { "44", "IV", "Jam nut receptacle" }, { "45", "IV", "Solder mount receptacle, hermetic" },
  { "46", "IV", "Plug, EMI grounding fingers" }, { "47", "IV", "Plug" }, { "48", "IV", "Weld mount receptacle, hermetic" },
}
local slashInfo = {}
for _, s in ipairs(slashes) do slashInfo[s[1]] = { series = s[2], style = s[3] } end

local classes = { "W", "F", "G", "T", "J", "M", "K", "S", "Z", "N", "Y" }
local classSet = {}
for _, c in ipairs(classes) do classSet[c] = true end
local contactTypes = {
  P = { "pin", "Pin contacts, 500 cycles" }, S = { "socket", "Socket contacts, 500 cycles" },
  H = { "pin", "Pin contacts, 1500 cycles" }, J = { "socket", "Socket contacts, 1500 cycles" },
  A = { "pin", "Pin insert, less contacts" }, B = { "socket", "Socket insert, less contacts" },
  Y = { "pin", "Hermetic pins with eyelet" }, Z = { "socket", "Hermetic sockets with eyelet" },
}
local contactOrder = { "P", "S", "H", "J", "A", "B", "Y", "Z" }
local keys = { "N", "A", "B", "C", "D", "E" }
local keySet = {}
for _, k in ipairs(keys) do keySet[k] = true end

-- Accepted wire range per contact size (AWG), from the MIL-DTL-38999 contact data; unknown sizes have none.
local awg = { ["22D"] = { 22, 28 }, ["20"] = { 20, 24 }, ["16"] = { 16, 20 }, ["12"] = { 12, 14 } }

-- Arrangements usable for D38999 Series III/IV: those without MIL-DTL-27599 contact sizes.
local inserts, insertList = {}, {}
for key, a in pairs(data) do
  local ok = shellCode[a.shell] ~= nil
  for _, c in ipairs(a.contacts) do
    if c[4] == "22M" or c[4] == "22" then ok = false end
  end
  if ok then
    local arr = string.match(key, "%-(%d+)$")
    local code = shellCode[a.shell] .. arr
    inserts[code] = { key = key, data = a }
    insertList[#insertList + 1] = { code = code, shell = a.shell, arr = tonumber(arr) }
  end
end
table.sort(insertList, function(x, y) if x.shell ~= y.shell then return x.shell < y.shell end return x.arr < y.arr end)

local function contactSummary(a)
  local count, order = {}, {}
  for _, c in ipairs(a.contacts) do
    if not count[c[4]] then order[#order + 1] = c[4]; count[c[4]] = 0 end
    count[c[4]] = count[c[4]] + 1
  end
  local parts = {}
  for _, s in ipairs(order) do parts[#parts + 1] = count[s] .. " x #" .. s end
  return table.concat(parts, ", ")
end

local insertValues = {}
for _, i in ipairs(insertList) do
  local a = inserts[i.code].data
  insertValues[#insertValues + 1] = { value = i.code, label = i.code .. "  (" .. inserts[i.code].key .. ": " ..
    contactSummary(a) .. (a.inactive and ", inactive for new design" or "") .. ")" }
end
local slashValues = {}
for _, s in ipairs(slashes) do slashValues[#slashValues + 1] = { value = s[1], label = "/" .. s[1] .. "  Series " .. s[2] .. " " .. s[3] } end
local contactValues = {}
for _, c in ipairs(contactOrder) do contactValues[#contactValues + 1] = { value = c, label = c .. "  " .. contactTypes[c][2] } end

local function check(o)
  if not slashInfo[o.slash] or not classSet[o.class] or not inserts[o.insert] or not contactTypes[o.contact] or not keySet[o.key] then
    error("invalid options", 3)
  end
end

local function partNumber(o)
  return "D38999/" .. o.slash .. o.class .. o.insert .. o.contact .. o.key
end

-- Simplified 3D body (LIB-03, LIB-06), mating face at z = 0, z towards the rear: a plug is its coupling nut and rear
-- body, a receptacle its front shell, square flange (wall mount, box mount) and rear body. Diameters follow the shell
-- size by a typical thread table: TO VERIFY against the slash sheet of the style used.
local function body(slash, shell)
  local thread = 15.9 + (shell - 9) / 2 * 3.6
  local style = slashInfo[slash].style
  if string.find(style, "Plug", 1, true) then
    return {
      { type = "cylinder", x = 0, y = 0, z = 0, diameter = thread + 5.0, length = 22.0 },
      { type = "cylinder", x = 0, y = 0, z = 22.0, diameter = thread, length = 12.0 },
    }
  end
  local b = { { type = "cylinder", x = 0, y = 0, z = 0, diameter = thread, length = 13.0 } }
  if string.find(style, "Jam nut", 1, true) then
    b[#b + 1] = { type = "cylinder", x = 0, y = 0, z = 13.0, diameter = thread + 9.0, length = 3.0 }
  else
    b[#b + 1] = { type = "box", x = 0, y = 0, z = 14.2, w = thread + 8.0, h = thread + 8.0, d = 2.4 }
  end
  b[#b + 1] = { type = "cylinder", x = 0, y = 0, z = 15.4, diameter = thread - 3.0, length = 10.0 }
  return b
end

local function round3(v)
  local r = math.floor(math.abs(v) * 1000 + 0.5) / 1000
  if v < 0 then r = -r end
  if r == 0 then r = 0 end
  return r
end

return {
  id = "d38999",
  family = "MIL-DTL-38999",
  kind = "connector",
  manufacturer = "MIL-spec (various)",
  description = "MIL-DTL-38999 Series III/IV, insert arrangements per MIL-STD-1560C",
  options = {
    { key = "slash", label = "Style (slash sheet)", values = slashValues },
    { key = "class", label = "Class (finish)", values = classes },
    { key = "insert", label = "Shell and insert arrangement", values = insertValues },
    { key = "contact", label = "Contacts", values = contactValues },
    { key = "key", label = "Polarization", values = keys },
  },
  examples = { "D38999/26WA35PN", "D38999/20WB35SN", "D38999/24FC98PA", "D38999/20WD97PN", "D38999/26WJ35SN",
               "D38999/20FE6PN", "D38999/46WG35SN" },

  decode = function(pn)
    local slash, class, code, contact, key = string.match(pn, "^D38999/(%d%d)(%u)([A-J]%d%d?%d?)(%u)(%u)$")
    if not slash or not slashInfo[slash] or not classSet[class] or not inserts[code] or not contactTypes[contact]
       or not keySet[key] then
      return nil
    end
    return { slash = slash, class = class, insert = code, contact = contact, key = key }
  end,

  encode = function(o)
    check(o)
    return partNumber(o)
  end,

  build = function(o)
    check(o)
    local ins = inserts[o.insert]
    local a = ins.data
    local gender = contactTypes[o.contact][1]
    local mirror = gender == "socket" and -1 or 1
    local cavities, maxR = {}, 0
    for _, c in ipairs(a.contacts) do
      local x, y = c[2] * 25.4 * mirror, c[3] * 25.4
      maxR = math.max(maxR, math.sqrt(x * x + y * y))
      local cav = { name = c[1], x = round3(x), y = round3(y), size = c[4] }
      if awg[c[4]] then cav.awg = awg[c[4]] end
      cavities[#cavities + 1] = cav
    end
    local s = slashInfo[o.slash]
    return {
      mpn = partNumber(o),
      description = string.format("MIL-DTL-38999 Series %s %s, shell %d, insert %s (%s), %s, key %s%s",
        s.series, string.lower(s.style), a.shell, ins.key, contactSummary(a), string.lower(contactTypes[o.contact][2]),
        o.key, a.inactive and " (insert inactive for new design)" or ""),
      family = "MIL-DTL-38999 Series " .. s.series,
      attributes = { shell_size = a.shell, arrangement = ins.key, service_rating = a.service, series = s.series,
                     class = o.class, polarization = o.key, inactive_insert = a.inactive },
      connector = {
        gender = gender,
        shell = tostring(a.shell),
        face = { shape = "circular", width = round3(2 * maxR + 3.0), height = round3(2 * maxR + 3.0) },
        cavities = cavities,
        body = body(o.slash, a.shell),
      },
    }
  end,
}
