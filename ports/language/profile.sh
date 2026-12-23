if [ -s /etc/lang ]; then
	read -r LANG < /etc/lang
	export LANG
fi
