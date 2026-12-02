source .venv/bin/activate
export DUT=/dev/cu.usbserial-11230
export SEEED=/dev/cu.usbserial-11210
alias RUN='python3 run.py --dut $DUT --seeed $SEEED'
alias AN='python3 analyze.py --offset-uv 0.0 --gain 0.9861'
