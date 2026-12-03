A seperate Markdown file for Marcus branch can be found in the main branch:

The "code" folder contains server specific C files.
The "hearders" folder conais heards for the code used in the server.

The Makefile has 3 main functions you can call:
make clean, remove old server.
make build, runs make clean and then builds a new server.
make run, run the serve with port 5003.
alternatively you can run it with ./server <port> manually.

Directly in the root you can find the files from the project aswell as the lonesha256 implementation that is used by the server aswell.


# Experiments:
As the experiments didn't actually require any new code after being implemented into the final design I have not made a seperate folder for them, 
i will instead explain exactly how to replicate them:
  # Compiler Optimization Experiments
  - Change the flag -O3 in the Makefile to either -O1, -O2, -O3 or remove it completely depending on which you want to test.
  - Server, Make sure no running server is present.
  - Server, run: make build
  - Server, run: make run
  - Client, run: run-client-experiments.sh
  - Now save the result somewhere and repeat for the next test value.
    
  # Thread Count Experiment:
  - Open code/main.c and change the line that says "#define THREADS 8" to the amount of threads you want to test.
  - Server, Make sure no running server is present.
  -  Server, run: make build
  - Server, run: make run
  - Client, run: run-client-experiments.sh
  - Now save the result somewhere and repeat for the next test value.
