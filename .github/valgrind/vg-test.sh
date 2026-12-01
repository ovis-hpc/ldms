#!/bin/bash

cd $(dirname $0) # work from script dir

parse_valgrind() {
    local f=$1
    O=$(awk -f vg-parse.awk < ${f} | grep "total bytes definitely lost")
    B=$(echo ${O} | cut -d " " -f 1)
    if [[ "${B}" != "0" ]]; then
	echo "============ " "'${2}'" " Valgrind Report ============"
	awk -f vg-parse.awk < ${f}
    fi
}

export SAMP_PORT=10001
export AGG_PORT=10002

echo "---------------- Starting Valgrind Tests ----------------"

# Start the sampler
S="valgrind --leak-check=full --log-file=vg-out-samp.log ldmsd -c vg-samp.conf -l vg-samp.log &"
echo "Starting ${S}"

eval ${S}
PID_S=$!
RC=$?
if [[ $RC != 0 ]]; then
    echo "Error ${RC} Launching the Sampler"
    exit -1
fi
sleep 5

# Start the aggregator
A="valgrind --leak-check=full --log-file=vg-out-agg.log ldmsd -c vg-agg.conf -l vg-agg.log &"
echo "Starting ${A}"
eval ${A}
PID_A=$!
RC=$?
if [[ $RC != 0 ]]; then
    echo Error ${RC} Launching the Aggregator
    exit -1
fi
sleep 10

vg_files=( "vg-out-samp.log" "vg-out-agg.log" )
vg_tests=( "Sampler" "Aggregator" )
for t in $(ls tests); do
     vg_out="vg-out-${t}.log"
    ./tests/${t} $vg_out
    if [[ $? -ne 0 ]]; then
	exit $?
    fi
    vg_files+=( $vg_out )
    vg_tests+=( $t )
done

kill -SIGTERM ${PID_S}
kill -SIGTERM ${PID_A}
wait ${PID_S}
wait ${PID_A}

# Evaluate the sampler and aggregator results
# parse_valgrind "vg-out-samp.log" "Sampler"
# parse_valgrind "vg-out-agg.log" "Aggregator"

# Evaluate all the test results
for i in ${!vg_tests[@]}; do
    parse_valgrind ${vg_files[${i}]} ${vg_tests[${i}]}
done
