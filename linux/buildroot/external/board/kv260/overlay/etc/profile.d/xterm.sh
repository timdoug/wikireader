# Color in the terminals of the desktop. The serial console keeps the plain
# prompt.
if [ -n "$DISPLAY" ]; then
	alias ls='ls --color=auto'
	PS1='\[\e[1;34m\]\w\[\e[0m\] \$ '
fi
