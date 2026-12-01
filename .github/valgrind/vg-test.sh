#!/bin/bash

LOG() {
	echo $(date) "$@"
}

INFO() {
	LOG INFO "$@"
}

ERROR() {
	LOG ERROR "$@"
}

ERR() {
	ERROR "$@"
}

# Start the sampler
S="valgrind --leak-check=full --log-file=vg-samp.log ldmsd -c vg-samp.conf &"
LOG "Starting ${S}..."
OUT_S=$( ${S} )
RC=$?
PID_S=$!
if [[ $RC != 0 ]]; then
    ERROR ${OUT_S}
    exit -1
fi

# Start the aggregator
A="valgrind --leak-check=full --log-file=vg-agg.log ldmsd -c vg-agg.conf &"
LOG "Starting ${A}..."
OUT_A=$( ${A} )
RC=$?
PID_A=$!
if [[ $RC != 0 ]]; then
    ERROR ${OUT_A}
    exit -1
fi

# Run ldms_ls against the sampler
LS="ldms_hs -h localhost -p 10001"
OUT_LS=$( ${LS} )
RC=$?
PID_LS=$!
LOG "$OUT_LS"

# Run ldms_ls against the aggregator
LA="ldms_hs -h localhost -p 10002"
OUT_LA=$( ${LS} )
RC=$?
PID_LA=$!
LOG "$OUT_LA"


