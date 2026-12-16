"""Build and run the BPX host tests with MSVC.

    python tests/run_host_tests.py [test_name ...]

Needs the Visual Studio 2022 C++ build tools. When cl.exe is not on PATH the
script re-runs itself inside vcvars64.bat. Executables go to build/host-tests/.
"""
import ctypes
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / 'main'
TESTS = ROOT / 'tests'
STUBS = TESTS / 'stubs'
OUTPUT = ROOT / 'build' / 'host-tests'

SESSION = 'brd_bbp_session brd_bbp_protocol'
BBP = 'brd_bbp brd_ble_identity ' + SESSION
MEASURE = 'brd_measurement brd_settings brd_settings_model ' + BBP
BLE_FAKE = 'ble_fake'

MODES = [(mode, polarity) for mode in ('load', 'auto') for polarity in ('positive', 'negative')]
FIX_CASES = ['ble-deferred', 'clear-ready', 'clear-spinning', 'clear-hold', 'high-after-32', 'startup-three']
RECOVERY_CASES = ['history-crc', 'history-length', 'history-version', 'history-read', 'history-open',
                  'history-write-fail', 'pending-clear', 'rename-pending', 'rename-success',
                  'rename-before-check', 'rename-at-stop', 'rename-after-stop', 'rename-gap-fail',
                  'rename-start-fail']
BOOT_FRAMES = ['ota', 'ota0', 'ota25', 'ota50', 'ota75', 'ota100', 'verify', 'done',
               'irnone', 'ir1', 'ir2', 'irboth']


def runs(*argument_lists):
    return [tuple(arguments) for arguments in argument_lists]


# (test, firmware sources, test support sources, runs)
CASES = [
    ('test_model', 'brd_settings_model', '', runs(())),
    ('test_ble_identity', 'brd_ble_identity', '', runs(())),
    ('test_hold_dynamic', 'brd_measurement', '', runs(())),
    ('test_falling_raw', 'brd_measurement ' + SESSION, '', runs(())),
    ('test_runtime', 'brd_measurement brd_settings brd_settings_model ' + SESSION, '', runs(())),
    ('test_ble', 'brd_settings_ble brd_settings_model brd_ble_identity', BLE_FAKE, runs(())),
    ('test_settings_usb', 'brd_settings_usb brd_settings_usb_protocol brd_settings brd_settings_model', '', runs(())),
    ('test_ble_services', BBP + ' brd_settings_ble brd_settings_model brd_ota brd_ota_protocol', BLE_FAKE, runs(())),
    ('test_auto_baseline', 'brd_measurement', '', runs(())),
    ('render_boot', '', '', runs(('boot.pgm',), *[(frame + '.pgm', frame) for frame in BOOT_FRAMES])),
    ('test_ota_protocol', 'brd_ota_protocol', '', runs(())),
    ('test_ota_runtime', 'brd_ota brd_ota_protocol brd_settings_model', BLE_FAKE, runs(())),
    ('test_ota_history', BBP, BLE_FAKE, runs(())),
    ('test_hold_guard', 'brd_measurement ' + SESSION, '', runs(())),
    ('test_load_hold_sequence', 'brd_measurement ' + SESSION, '', runs(())),
    ('test_trigger_sequence', 'brd_measurement ' + SESSION, '', runs(())),
    ('test_bbp_link', BBP, BLE_FAKE, runs(*[(str(case),) for case in range(1, 7)])),
    ('test_battery_curve', 'brd_battery', '', runs(())),
    ('test_measurement_fixes', MEASURE, BLE_FAKE,
     runs(*[(case, mode, polarity) for mode, polarity in MODES for case in FIX_CASES])),
    ('test_bbp_recovery', BBP, BLE_FAKE, runs(*[(case,) for case in RECOVERY_CASES])),
]


def find_vcvars():
    installer = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'))
    vswhere = installer / 'Microsoft Visual Studio' / 'Installer' / 'vswhere.exe'
    if vswhere.exists():
        found = subprocess.run([str(vswhere), '-latest', '-products', '*', '-requires',
                                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property',
                                'installationPath'], capture_output=True, text=True).stdout.strip()
        if found:
            return Path(found) / 'VC' / 'Auxiliary' / 'Build' / 'vcvars64.bat'
    return None


def ensure_msvc():
    if os.environ.get('VCINSTALLDIR'):
        return
    vcvars = find_vcvars()
    if not vcvars or not vcvars.exists():
        sys.exit('MSVC not found: install the Visual Studio C++ build tools.')
    command = f'call "{vcvars}" >nul && "{sys.executable}" "{Path(__file__).resolve()}" {" ".join(sys.argv[1:])}'
    sys.exit(subprocess.run(command, shell=True).returncode)


def firmware_version():
    return (ROOT / 'version.txt').read_text(encoding='utf-8').strip()


def compiler(version):
    return ['cl', '/nologo', '/EHsc', '/utf-8', '/std:c++17', f'/DPROJECT_FIRMWARE_VERSION="{version}"',
            '/I', str(STUBS), '/I', str(MAIN)]


def compile_in(directory, command):
    return subprocess.run(command, cwd=directory, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors='replace', timeout=300, env={**os.environ, 'VSLANG': '1033'})


def build_and_run(case, version):
    name, sources, support, run_list = case
    directory = OUTPUT / name
    directory.mkdir(parents=True, exist_ok=True)
    executable = directory / (name + '.exe')
    command = compiler(version) + ['/Fe:' + str(executable), str(TESTS / (name + '.cpp'))]
    command += [str(MAIN / (source + '.cpp')) for source in sources.split()]
    command += [str(TESTS / (source + '.cpp')) for source in support.split()]
    build = compile_in(directory, command)
    if build.returncode:
        return False, f'BUILD FAIL {name}\n{build.stdout}'
    for arguments in run_list:
        result = subprocess.run([str(executable), *arguments], cwd=directory, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, errors='replace', timeout=60)
        if result.returncode:
            label = ' '.join((name, *arguments))
            return False, f'FAIL {label} (exit {result.returncode})\n{result.stdout.strip()}'
    return True, f'PASS {name} ({len(run_list)} run{"s" if len(run_list) != 1 else ""})'


def syntax_check(version):
    """Every firmware source must compile against the host stubs (except the NimBLE transport)."""
    directory = OUTPUT / 'syntax'
    directory.mkdir(parents=True, exist_ok=True)
    sources = [str(path) for path in sorted(MAIN.glob('*.cpp')) if path.name != 'brd_ble_transport.cpp']
    result = compile_in(directory, compiler(version) + ['/Zs', *sources])
    if result.returncode:
        return False, f'BUILD FAIL syntax\n{result.stdout}'
    return True, f'PASS syntax ({len(sources)} sources)'


def dxf_geometry():
    result = subprocess.run([sys.executable, str(TESTS / 'test_ir_dxf_geometry.py')], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, errors='replace', timeout=60)
    if result.returncode:
        return False, f'FAIL test_ir_dxf_geometry\n{result.stdout.strip()}'
    return True, 'PASS test_ir_dxf_geometry'


def main():
    ensure_msvc()
    if os.name == 'nt':
        # No crash dialogs: a failing assert must end the run, not wait for a click.
        ctypes.windll.kernel32.SetErrorMode(0x0001 | 0x0002)
    wanted = set(sys.argv[1:])
    extra = {'syntax', 'test_ir_dxf_geometry'}
    unknown = wanted - {case[0] for case in CASES} - extra
    if unknown:
        sys.exit('Unknown test: ' + ', '.join(sorted(unknown)))
    cases = [case for case in CASES if not wanted or case[0] in wanted]
    version = firmware_version()
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        jobs = [pool.submit(build_and_run, case, version) for case in cases]
        if not wanted or 'syntax' in wanted:
            jobs.append(pool.submit(syntax_check, version))
        if not wanted or 'test_ir_dxf_geometry' in wanted:
            jobs.append(pool.submit(dxf_geometry))
        results = [job.result() for job in jobs]
    for _, message in results:
        print(message, flush=True)
    passed = sum(ok for ok, _ in results)
    print(f'{passed}/{len(results)} host tests passed')
    sys.exit(0 if passed == len(results) else 1)


if __name__ == '__main__':
    main()
