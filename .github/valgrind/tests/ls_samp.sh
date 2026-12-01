#/bin/bash

# Run ldms_ls against the sampler
valgrind --leak-check=full --log-file=$1 ldms_ls -h 127.0.0.1 -p ${SAMP_PORT} > /dev/null
