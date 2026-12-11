"""Smart Home Monitor: configure the loggers over USB, manage them over MQTT.

    python smart_home_monitor.py
"""

import sys

from shm.application.main_window import run

if __name__ == "__main__":
    sys.exit(run(sys.argv))
