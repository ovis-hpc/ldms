#/bin/bash

# Run ldms_ls -lv against the sampler
valgrind --leak-check=full --log-file=$1 ldms_ls -h 127.0.0.1 -p ${SAMP_PORT} -lv > /dev/null
