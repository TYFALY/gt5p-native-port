# boot to the main menu in racetest2 (run from work/); boot_race.py = race.py with a longer wait for the main menu
[ -e PERF_LOCK ] && { echo locked; exit 1; }
RACE_EXE=${CAR_EXE:-recomp/build/gt5p.exe} RACE_DIR=racetest2 GT5P_ARGS="--debug ${CAR_ARGS:---res=2 --ssx=2 --ssy=2 --texup --rtgi --fxaa}" python tools/cars/boot_race.py --menu
