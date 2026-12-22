if [ -z "$WAYLAND_DISPLAY$DISPLAY" ] && [ "$(id -u)" != 0 ] && [ -r /etc/session ]; then
	case $(tty) in
	/dev/tty[0-9]*)
		read -r session < /etc/session
		if "$session" > "$XDG_RUNTIME_DIR/session.log" 2>&1; then
			exit
		fi
		echo "$session stopped with an error, see $XDG_RUNTIME_DIR/session.log"
		;;
	esac
fi
