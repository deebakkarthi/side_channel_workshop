fr: covert-fr.c
	gcc covert-fr.c -o covert-fr
pp: covert-pp.c
	gcc covert-pp.c -o covert-pp
all: fr pp
	gcc covert-pp.c -o covert-pp
	gcc covert-fr.c -o covert-fr
