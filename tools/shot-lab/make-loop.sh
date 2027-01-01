#!/bin/sh
# Builds looprec. It needs the OBS headers as the workflow fetches them for tests/test-x70-v2.cpp:
#   OBS_INC="-I<stub> -I<obs-src>/libobs" ./make-loop.sh
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
cd "$R"
g++ -O2 -std=c++17 $OBS_INC -Isrc -Itests tools/shot-lab/looprec.cpp tests/obs-stubs-v2.cpp src/x70-v2.cpp src/x70-shot-desk.cpp src/x70-shot-planner.cpp src/x70-fast-line.cpp src/x70-telemetry.cpp src/x70-stage-estimator.cpp src/x70-framing-law.cpp src/x70-calibration.cpp src/x70-status.cpp src/presenter-tracker.cpp src/ptz-backend.cpp -lpthread -o tools/shot-lab/looprec
echo built looprec
g++ -O2 -std=c++17 $OBS_INC -Isrc -Itests tools/shot-lab/looprand.cpp tests/obs-stubs-v2.cpp src/x70-v2.cpp src/x70-shot-desk.cpp src/x70-shot-planner.cpp src/x70-fast-line.cpp src/x70-telemetry.cpp src/x70-stage-estimator.cpp src/x70-framing-law.cpp src/x70-calibration.cpp src/x70-status.cpp src/presenter-tracker.cpp src/ptz-backend.cpp -lpthread -o tools/shot-lab/looprand
echo built looprand
