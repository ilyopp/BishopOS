bar {
	position = "top",
	height = 30,
	color = "#0d0e0fcc",
	text = "#c3c6c8",
	font = "Inter 10",
	left = { workspaces() },
	center = { title({ color = "#8f9398" }) },
	right = {
		network(),
		volume(),
		battery(),
		clock("%d/%m   %H:%M", { color = "#ffffff" }),
		{
			width = 14,
			hover = { background = "#303338" }, radius = 6, inset = 4,
			draw = function(c, w, h)
				c:ring("#c3c6c8", 1.5, w / 2, h / 2 + 0.5, 5, 35, 325)
				c:line("#c3c6c8", 1.5, w / 2, h / 2 - 6, w / 2, h / 2)
			end,
			click = "/usr/lib/bishop-hyprland/menu",
		},
	},
}
