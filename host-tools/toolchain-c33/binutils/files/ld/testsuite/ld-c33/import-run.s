# Two relative words separate the imports before the final link.
# Keeping the addends different also checks the destinations of the runs.
	.data
	.long	zulu+8
	.long	.Lstart
	.long	alpha+12
	.long	zulu+4
	.long	.Lend
.Lstart:
	.long	bravo
	.long	alpha-4
	.long	bravo+24
	.long	zulu
.Lend:
	.long	0
