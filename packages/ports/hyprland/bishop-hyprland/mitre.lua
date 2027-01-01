local light = os.getenv("BISHOP_THEME") == "light"
local button, over, quiet = "#33373ce6", "#4a5057f2", "#a9afb8"
if light then
	button, over, quiet = "#fbfbf9e6", "#ffffff", "#6b7078"
	look = {
		ink = "#1e2226", faint = "#a9adb3", panel = "#f6f6f4f8", border = "#c3c6c8", hover = "#dfe2e5",
		active = "#2b2f34", on_active = "#f4f5f6",
	}
end
local ink = look.ink

local function round(options)
	local look = {
		color = ink, background = button, hover = { background = over },
		radius = 14, inset = 5, padding = 12, min = 28,
	}
	for key, value in pairs(options or {}) do look[key] = value end
	return look
end

bar {
	position = "top",
	height = 38,
	color = "#00000000",
	text = ink,
	font = "Inter 10",
	padding = 10,
	spacing = 6,
	left = {
		workspaces(round {
			color = quiet, padding = 9,
			active = { color = look.on_active, background = look.active, hover = {} },
			urgent = { color = "#ffffff", background = "#8a2f2f" },
		}),
	},
	center = { title(round { hover = {}, most = 60 }) },
	right = {
		network(round { padding = function() return links() and links().radio and 12 or 6 end }),
		volume(round()),
		battery(round { hover = {} }),
		clock("%d/%m   %H:%M", round { hover = {} }),
		round {
			width = 14, padding = 7,
			draw = function(c, w, h) c:ring(ink, 1.8, w / 2, h / 2, 5.5, 0, 360) end,
			panel = panel({
				entry { text = "Power off", click = "doas -n poweroff" },
				entry { text = "Restart", click = "doas -n reboot" },
				entry { text = "Log out", click = "hyprctl dispatch 'hl.dsp.exit()'" },
				entry { text = "Lock", click = "/usr/lib/bishop-hyprland/keys lock" },
			}, { width = 190 }),
		},
	},
}
