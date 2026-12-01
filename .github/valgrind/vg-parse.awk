BEGIN {
	total = 0.0
	false_positive = 0
}

/==[0-9]+==[[:space:]][0-9]+.*definitely.*/ {
	out=1
	item = 1
	stack[0] = $0
	count = $2
	total = total + $2
	next
}

/==[0-9]+==[[:space:]][0-9]+.*possibly.*/ {
	out=0
	if (item != 0 && false_positive == 0) {
		for (line in stack)
			print stack[line]
	}
	item = 0
	delete stack
	false_positive = 0
	next
}

	{
		# skip non-traceback output
		if ($2 != "at" && $2 != "by") {
			next
		}
		if (out == 1) {
			stack[item] = $0
			item = item + 1
			if ($4 == "getaddrinfo") {
				# getaddrinfo() is a known false positive. This does not mean
				# that it can't be abused, but event when it is not libc caches
				# this address in a place that valgrind can't see it.
				false_positive = 1
				total = total - count
			}
		}
	}

END {
	# If the last section was 'definitely lost' print it.
	if (item != 0) {
		for (line in stack)
			print stack[line]
	}
	print total " total bytes definitely lost"
}
