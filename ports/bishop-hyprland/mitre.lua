local ink = "#e6ebf2"

local function round(options)
	local look = {
		color = ink, background = "#33373ce6", hover = { background = "#4a5057f2" },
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
			color = "#a9afb8", padding = 9,
			active = { color = "#14171a", background = "#c9d1de", hover = { background = "#e6ebf2" } },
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
