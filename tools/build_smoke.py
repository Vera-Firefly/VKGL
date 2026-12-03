"""Package the native Android rendering smoke test using an existing SDK/NDK/JDK."""
import argparse, os, platform, re, subprocess, zipfile
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument('--sdk', required=True); p.add_argument('--ndk', required=True); p.add_argument('--jdk', required=True)
a = p.parse_args()
root = Path(__file__).resolve().parents[1]
sdk, ndk, jdk = map(Path, (a.sdk, a.ndk, a.jdk))
out = root/'build'/'smoke'; out.mkdir(parents=True, exist_ok=True)
env = os.environ.copy(); env['JAVA_HOME'] = str(jdk); env['PATH'] = str(jdk/'bin') + os.pathsep + env['PATH']
def run(args): subprocess.run([str(x) for x in args], check=True, cwd=root, env=env)
def version(path): return tuple(int(x) for x in re.findall(r'\d+', path.name))
bt = max((sdk/'build-tools').iterdir(), key=version)
android_jar = max((sdk/'platforms').glob('android-*'), key=version)/'android.jar'
windows = os.name == 'nt'
exe = '.exe' if windows else ''
host = 'windows-x86_64' if windows else ('darwin-x86_64' if platform.system() == 'Darwin' else 'linux-x86_64')
clang = ndk/f'toolchains/llvm/prebuilt/{host}/bin/clang++{exe}'
for lib in ('libVKGL32.so', 'libVKGL32_EGL.so', 'libc++_shared.so'):
    if not (root/'libs/arm64-v8a'/lib).is_file(): p.error(f'Missing {lib}; run ndk-build first')
run([clang, '--target=aarch64-linux-android24', '-shared', '-fPIC', '-std=c++17', '-Iinclude/Khronos', '-Iinclude', 'tests/android/smoke.cpp', '-Llibs/arm64-v8a', '-lVKGL32_EGL', '-lVKGL32', '-landroid', '-llog', '-o', out/'libvkgl_smoke.so'])
unsigned = out/'unsigned.apk'
run([bt/f'aapt{exe}', 'package', '-f', '-M', 'tests/android/AndroidManifest.xml', '-I', android_jar, '-F', unsigned])
with zipfile.ZipFile(unsigned, 'a') as z:
    for lib in list((root/'libs/arm64-v8a').glob('*.so')) + [out/'libvkgl_smoke.so']:
        z.write(lib, 'lib/arm64-v8a/' + lib.name)
key = out/'debug.keystore'
if not key.exists(): run([jdk/f'bin/keytool{exe}', '-genkeypair', '-keystore', key, '-storepass', 'android', '-keypass', 'android', '-alias', 'androiddebugkey', '-dname', 'CN=Android Debug', '-keyalg', 'RSA', '-validity', '10000'])
run([bt/f'zipalign{exe}', '-f', '-P', '16', '4', unsigned, out/'aligned.apk'])
run([bt/('apksigner.bat' if windows else 'apksigner'), 'sign', '--ks', key, '--ks-pass', 'pass:android', '--out', out/'vkgl-smoke.apk', out/'aligned.apk'])
print(out/'vkgl-smoke.apk')
