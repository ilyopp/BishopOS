local runtime = os.getenv("XDG_RUNTIME_DIR") or "/tmp"

function json(s)
	local at, value = 1, nil
	local plain = { b = "\b", f = "\f", n = "\n", r = "\r", t = "\t" }
	local function skip()
		at = s:find("%S", at) or #s + 1
		return s:sub(at, at)
	end
	local function text()
		local out, from = {}, at + 1
		while true do
			local stop = s:find('["\\]', from)
			if not stop then error("json: unfinished text") end
			out[#out + 1] = s:sub(from, stop - 1)
			if s:sub(stop, stop) == '"' then
				at = stop + 1
				return table.concat(out)
			end
			local c = s:sub(stop + 1, stop + 1)
			from = stop + 2
			if c == "u" then
				local n = tonumber(s:sub(from, from + 3), 16) or 63
				from = from + 4
				if n >= 0xd800 and n < 0xdc00 and s:sub(from, from + 1) == "\\u" then
					n = 0x10000 + (n - 0xd800) * 1024 + (tonumber(s:sub(from + 2, from + 5), 16) or 0xdc00) - 0xdc00
					from = from + 6
				end
				c = utf8.char(n)
			end
			out[#out + 1] = plain[c] or c
		end
	end
	local function group(stop, one)
		local out = {}
		at = at + 1
		while skip() ~= stop do
			if at > #s then error("json: unfinished") end
			one(out)
			if skip() == "," then at = at + 1 end
		end
		at = at + 1
		return out
	end
	function value()
		local c = skip()
		if c == '"' then return text() end
		if c == "[" then
			return group("]", function(out) out[#out + 1] = value() or false end)
		end
		if c == "{" then
			return group("}", function(out)
				local key = text()
				if skip() ~= ":" then error("json: no value") end
				at = at + 1
				out[key] = value()
			end)
		end
		local word = s:match("^[%w%+%-%.]+", at)
		if not word then error("json: unexpected " .. c) end
		at = at + #word
		if word == "true" then return true end
		if word == "false" then return false end
		return tonumber(word)
	end
	return value()
end

function with(item, options)
	for key, value in pairs(options or {}) do item[key] = value end
	return item
end

function every(seconds, call)
	local function again()
		after(seconds, again)
		call()
	end
	again()
end

local waiting = {}
function on_key(call) waiting[#waiting + 1] = call end
listen("bishop-bar", function()
	for _, call in ipairs(waiting) do call() end
	refresh()
end)

desktop = { list = {}, title = "", go = function() end }

local function parsed(s)
	local ok, value = pcall(json, s or "")
	return ok and value or nil
end

local function sorted(list)
	table.sort(list, function(a, b)
		if a.number ~= b.number then return a.number < b.number end
		return a.name < b.name
	end)
	desktop.list = list
	refresh()
end

local function hyprland(dir)
	local function look()
		local spaces, screens = parsed(ask(dir .. "/.socket.sock", "j/workspaces")), parsed(ask(dir .. "/.socket.sock", "j/monitors"))
		if not spaces or not screens then return end
		local shown, focused, list = {}, nil, {}
		for _, m in ipairs(screens) do
			shown[m.name] = m.activeWorkspace and m.activeWorkspace.name
			if m.focused then focused = m.name end
		end
		for _, w in ipairs(spaces) do
			local name = tostring(w.name)
			if not name:find("^special") then
				list[#list + 1] = { name = name, number = tonumber(w.id) or tonumber(name) or 0, output = w.monitor,
					visible = shown[w.monitor] == name, focused = shown[w.monitor] == name and w.monitor == focused, windows = w.windows }
			end
		end
		sorted(list)
	end
	function desktop.go(w)
		local to = w.number > 0 and tostring(w.number) or string.format("%q", "name:" .. w.name)
		local said = ask(dir .. "/.socket.sock", "/dispatch hl.dsp.focus({ workspace = " .. to .. " })")
		if said ~= "ok" then ask(dir .. "/.socket.sock", "/dispatch workspace " .. (w.number > 0 and w.number or "name:" .. w.name)) end
	end
	local rest = ""
	attach(dir .. "/.socket2.sock", function(data)
		rest = rest .. data
		local changed
		for line in rest:gmatch("([^\n]*)\n") do
			local event, value = line:match("^(%w+)>>(.*)")
			if event == "activewindow" then
				desktop.title = value:match("^[^,]*,(.*)") or ""
				refresh()
			elseif event and (event:find("workspace") or event:find("^focusedmon") or event:find("^monitor") or event:find("window$")) then
				changed = true
			end
		end
		rest = rest:match("[^\n]*$")
		if changed then look() end
	end)
	desktop.title = (parsed(ask(dir .. "/.socket.sock", "j/activewindow")) or {}).title or ""
	look()
end

local function sway(path)
	local function message(kind, body) return "i3-ipc" .. string.pack("=I4I4", #body, kind) .. body end
	local function tell(kind, body) return parsed((ask(path, message(kind, body or ""), 14) or ""):sub(15)) end
	local function look()
		local list = {}
		for _, w in ipairs(tell(1) or {}) do
			list[#list + 1] = { name = w.name, number = w.num < 0 and 1 << 30 or w.num, output = w.output,
				visible = w.visible, focused = w.focused, urgent = w.urgent }
		end
		sorted(list)
	end
	function desktop.go(w) tell(0, "workspace " .. string.format("%q", w.name)) end
	local rest = ""
	attach(path, function(data)
		rest = rest .. data
		while #rest >= 14 do
			local size, kind = string.unpack("=I4I4", rest, 7)
			if #rest < 14 + size then break end
			local body = rest:sub(15, 14 + size)
			rest = rest:sub(15 + size)
			if kind == 0x80000000 then
				look()
			elseif kind == 0x80000003 then
				local event = parsed(body) or {}
				local window = event.container or {}
				if event.change == "focus" or (event.change == "title" and window.focused) then
					desktop.title = window.name or ""
				elseif event.change == "close" then
					desktop.title = ""
				end
				refresh()
			end
		end
	end, message(2, '["workspace","window"]'))
	local function active(node)
		if node.focused then return node.pid and node.name end
		for _, kind in ipairs { "nodes", "floating_nodes" } do
			for _, child in ipairs(node[kind] or {}) do
				local name = active(child)
				if name then return name end
			end
		end
	end
	desktop.title = active(tell(4) or {}) or ""
	look()
end

if os.getenv("HYPRLAND_INSTANCE_SIGNATURE") then
	hyprland(runtime .. "/hypr/" .. os.getenv("HYPRLAND_INSTANCE_SIGNATURE"))
elseif os.getenv("SWAYSOCK") then
	sway(os.getenv("SWAYSOCK"))
end

function workspaces(options)
	options = options or {}
	return {
		items = function(output)
			local out = {}
			for _, w in ipairs(desktop.list) do
				if options.all or w.output == output then
					local item = {
						text = options.label and options.label(w) or w.name, padding = 9, min = 26, radius = 6, inset = 4,
						color = "#8f9398", hover = { color = "#ffffff" },
						click = function() desktop.go(w) end,
					}
					for key, value in pairs(options) do
						if key ~= "active" and key ~= "all" and key ~= "label" and key ~= "urgent" then item[key] = value end
					end
					if w.visible then with(item, options.active or { color = "#ffffff", background = "#303338" }) end
					if w.urgent then with(item, options.urgent or { background = "#7a1f1f" }) end
					out[#out + 1] = item
				end
			end
			return out
		end,
	}
end

function title(options)
	local most = options and options.most or 80
	return with({
		text = function()
			local s = desktop.title
			if s == "" then return nil end
			local stop = utf8.len(s) and utf8.len(s) > most and utf8.offset(s, most)
			return stop and s:sub(1, stop - 1) .. "…" or s
		end,
	}, options)
end

function clock(format, options)
	return with({ text = function() return os.date(format or "%d/%m  %H:%M") end, every = (format or ""):find("%%[STXcr]") and 1 or 60 }, options)
end

function command(line, seconds, options)
	local said
	every(seconds or 10, function()
		capture(line, function(out)
			local first = out:match("^[^\n]*")
			if first ~= said then
				said = first
				refresh()
			end
		end)
	end)
	return with({ text = function() return said ~= "" and said or nil end }, options)
end

function power()
	local dir, all = "/sys/class/power_supply/", {}
	for _, name in ipairs(list(dir)) do
		local level = tonumber(read(dir .. name .. "/capacity") or "")
		if level and read(dir .. name .. "/scope") ~= "Device" then
			local state = read(dir .. name .. "/status")
			all[#all + 1] = { name = name, level = level, charging = state == "Charging" or state == "Full" or state == "Not charging" }
		end
	end
	return all
end

function battery(options)
	local ink, low = options and options.color or "#c3c6c8", options and options.low or "#d98080"
	local function first() return power()[1] end
	return with({
		every = 5,
		width = 22,
		text = function()
			local b = first()
			return b and b.level .. " %"
		end,
		draw = function(c, w, h)
			local b = first()
			if not b then return end
			local tone, y = b.level <= 15 and not b.charging and low or ink, h // 2 - 5
			c:frame(tone, 1, 0, y, w - 3, 11, 3)
			c:fill(tone, w - 2, y + 3, 2, 5, 1)
			c:fill(tone, 2, y + 2, math.max(1, (w - 7) * math.min(b.level, 100) / 100), 7, 1)
			if b.charging then
				local x = (w - 3) / 2
				c:shape("#0d0e0f", x + 2, y - 1, x - 5, y + 6.5, x, y + 6.5, x - 2, y + 12, x + 5, y + 4.5, x, y + 4.5)
				c:shape("#ffffff", x + 1, y + 1, x - 3, y + 6, x + 0.5, y + 6, x - 1, y + 10, x + 3, y + 5, x - 0.5, y + 5)
			end
		end,
	}, options)
end

function volume(options)
	local ink, level, muted = options and options.color or "#c3c6c8", nil, false
	local function look()
		capture("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2> /dev/null", function(out)
			local n = tonumber(out:match("([%d%.]+)"))
			local new, off = n and math.floor(n * 100 + 0.5), out:find("MUTED") ~= nil
			if new ~= level or off ~= muted then
				level, muted = new, off
				refresh()
			end
		end)
	end
	local function set(how) capture("wpctl " .. how, look) end
	every(5, look)
	on_key(look)
	return with({
		width = 16,
		text = function() return level and (muted and "–" or level .. " %") end,
		draw = function(c, w, h)
			if not level then return end
			local y = h / 2
			c:shape(ink, 0, y - 2, 3, y - 2, 7, y - 6, 7, y + 6, 3, y + 2, 0, y + 2)
			if muted then
				c:line(ink, 1.5, 10, y - 2.5, 15, y + 2.5)
				c:line(ink, 1.5, 15, y - 2.5, 10, y + 2.5)
			else
				if level > 0 then c:ring(ink, 1.5, 7, y, 4, 45, 135) end
				if level > 50 then c:ring(ink, 1.5, 7, y, 7.5, 45, 135) end
			end
		end,
		click = function() set("set-mute @DEFAULT_AUDIO_SINK@ toggle") end,
		scroll = function(way) set("set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%" .. (way > 0 and "+" or "-")) end,
	}, options)
end

function links()
	local dir, best = "/sys/class/net/", nil
	for _, name in ipairs(list(dir)) do
		if name ~= "lo" and read(dir .. name .. "/operstate") == "up" then
			local signal = (read("/proc/net/wireless") or ""):match(name:gsub("%p", "%%%0") .. ":%s*%x+%s+(%d+)")
			local radio = #list(dir .. name .. "/wireless") > 0 or #list(dir .. name .. "/phy80211") > 0 or signal ~= nil
			local link = { name = name, radio = radio, signal = signal and math.min(100, math.floor(tonumber(signal) * 100 / 70 + 0.5)) }
			if not best or (best.radio and not radio) then best = link end
		end
	end
	return best
end

look = {
	ink = "#e6ebf2", faint = "#6b7078", panel = "#1b1d1ff5", border = "#3d4146", hover = "#33373c",
	active = "#c9d1de", on_active = "#14171a",
}

function panel(items, options)
	return with({
		items = items, width = 220, row = 34, padding = 8, spacing = 2, radius = 14,
		color = look.panel, border = look.border,
	}, options)
end

function entry(item, options)
	return with(with({ padding = 12, radius = 10, color = look.ink, hover = { background = look.hover } }, options), item)
end

local function waves(c, ink, h, signal)
	for i = 1, 3 do
		c:ring(signal and signal > (i - 1) * 30 and ink or look.faint, 1.5, 8, h / 2 + 5, i * 3.6 - 1.2, -45, 45)
	end
end

local air = { list = {}, busy = 0 }

local function scan()
	if air.joining or os.time() < air.busy or os.time() < (air.next or 0) then return end
	air.busy = os.time() + 31
	after(32, refresh)
	capture("doas -n wifi list 2> /dev/null", function(out)
		local found = {}
		for line in out:gmatch("[^\n]+") do
			local signal, lock, state, name = line:match("^(%-?%d+)\t(%l+)\t(%l+)\t(.+)$")
			if name and #found < 12 then
				found[#found + 1] = { signal = (tonumber(signal) + 90) * 2, lock = lock, state = state, name = name }
			end
		end
		air.list, air.busy, air.next = found, 0, os.time() + 10
		refresh()
	end)
end

local function quoted(s) return "'" .. s:gsub("'", "'\\''") .. "'" end

local function say(note)
	air.note = note
	refresh()
	after(6, function()
		if air.note == note then
			air.note = nil
			refresh()
		end
	end)
end

local function join(net)
	local how = net.state == "new" and net.lock == "locked" and "locked" or "known"
	local prompt = "Password of " .. net.name .. ":"
	watch("/usr/lib/mitre/join " .. quoted(net.name) .. " " .. how .. " " .. quoted(prompt), function(line)
		air.joining = line == "wait"
		if air.joining then
			air.note = "Connecting…"
			refresh()
		elseif line == "refused" then
			say("Wrong password")
		elseif line == "failed" then
			say("No connection")
		else
			air.note = nil
			refresh()
		end
	end)
end

local function wireless()
	for _, name in ipairs(list("/sys/class/net/")) do
		if #list("/sys/class/net/" .. name .. "/phy80211") > 0 then return true end
	end
end

local function joined() return (read("/run/wifi.status") or ""):match("^connected (.+)") end

function networks(options, rows)
	return with(panel(function()
		local link, out = links(), {}
		if link and not link.radio then
			out[1] = entry({ text = "Wired connection", hover = {} }, rows)
		elseif not wireless() then
			out[1] = entry({ text = "No network", hover = {} }, rows)
		end
		if not wireless() then return out end
		local now = link and link.radio and joined()
		for _, net in ipairs(air.list) do
			local item = entry({
				text = net.name, width = 16, gap = 10,
				draw = function(c, w, h) waves(c, net.name == now and look.on_active or look.ink, h, net.signal) end,
			}, rows)
			if net.name == now then
				with(item, { color = look.on_active, background = look.active, hover = {} })
			else
				item.click = function() join(net) end
			end
			out[#out + 1] = item
		end
		if #air.list == 0 then
			out[#out + 1] = entry({ text = os.time() < air.busy and "Looking for networks…"
				or "No network in range", hover = {} }, rows)
		end
		if now then
			out[#out + 1] = entry({ text = "Disconnect", click = "doas -n wifi off" }, rows)
		end
		return out
	end, { width = 260, open = scan }), options)
end

function network(options)
	local ink = options and options.color or "#c3c6c8"
	return with({
		every = 5,
		width = 16,
		panel = networks(),
		text = function()
			local link = links()
			return air.note or (link and link.radio and joined()) or ""
		end,
		draw = function(c, w, h)
			local link, y = links(), h / 2
			if link and not link.radio then
				c:frame(ink, 1.5, 1, y - 5, 14, 10, 2)
				c:line(ink, 1.5, 5, y + 7, 11, y + 7)
				return
			end
			waves(c, ink, h, link and (link.signal or 100))
			if not link then c:line(ink, 1.5, 3, y - 6, 13, y + 6) end
		end,
	}, options)
end
