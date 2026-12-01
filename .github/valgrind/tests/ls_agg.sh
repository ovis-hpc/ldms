#!/bin/bash

# Run ldms_ls against the aggregator
valgrind --leak-check=full --log-file=$1 ldms_ls -h 127.0.0.1 -p ${AGG_PORT} > /dev/null
