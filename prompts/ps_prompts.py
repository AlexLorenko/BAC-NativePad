"""PlayStation button prompts for Batman: Arkham City - installer / restorer.

Patches the player's own game packages in place (originals are backed up first),
or restores the backed-up originals. Built into a single exe with PyInstaller.
"""
import sys, os, shutil, subprocess, time, traceback
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import patch

PACKAGES = """BatCave_B1 BmGame CombatRooftop Court_B1_CH0 EndGameCredits_A1 Frontend FunFair
GCPD_A1_CH0 GCPD_A1_Ch5 GCPD_A1_Ch6789 IcebergLounge MeatPacking_B1 Museum_A1_CH0
Museum_A1_Ch3c_Anim Museum_B1_CH0 Museum_S1_Ch56789 OW_A3_CW_Ch2 OW_A7_Ch4 OW_D3_CH0
OW_E8_Ch0 OW_R8_ChR1 PDLCIN PDLCOW PDLCSM Playable_Batman_SF Playable_BruceWayne_SF
Playable_Catwoman_SF Playable_Nightwing_SF Playable_RobinStoryDLC_SF Playable_Robin_SF
Startup Steel_A1_CH0 Steel_A1_CH2_Anim_NoStart Steel_B2_Ch6789 Steel_B3_CH0 Train_B1
Under_A3_CH0 Under_B6_CH0 Under_S1_CH0 Under_S3_Ch4 WayneArmory WayneManor""".split()
BACKUP_DIR = 'PSPrompts_Backup'


def here():
    return os.path.dirname(sys.executable if getattr(sys, 'frozen', False) else os.path.abspath(__file__))


def find_game(start):
    """Walk up from start looking for the folder that holds BmGame\\CookedPCConsole."""
    d = os.path.abspath(start)
    while True:
        if os.path.isdir(os.path.join(d, 'BmGame', 'CookedPCConsole')):
            return d
        parent = os.path.dirname(d)
        if parent == d:
            return None
        d = parent


def game_running():
    try:
        out = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq BatmanAC.exe', '/NH'],
                             capture_output=True, text=True, creationflags=0x08000000).stdout
        return 'batmanac.exe' in out.lower()
    except Exception:
        return False


def install(game):
    cooked = os.path.join(game, 'BmGame', 'CookedPCConsole')
    backup = os.path.join(game, BACKUP_DIR)
    os.makedirs(backup, exist_ok=True)
    names = [n + '.upk' for n in PACKAGES if os.path.isfile(os.path.join(cooked, n + '.upk'))]
    if not names:
        print('No matching game packages found. Is this Batman: Arkham City GOTY?')
        return False
    ok = fail = 0
    t0 = time.time()
    for i, f in enumerate(names, 1):
        target = os.path.join(cooked, f)
        bak = os.path.join(backup, f)
        print(f'[{i}/{len(names)}] {f}', flush=True)
        try:
            # Always patch from the untouched original, so running twice is safe.
            if not os.path.isfile(bak):
                shutil.copy2(target, bak)
            tmp = target + '.pstmp'
            if patch.patch_package(bak, tmp, log=lambda s: None):
                os.replace(tmp, target)
                ok += 1
            else:
                print('   (nothing to change)')
        except Exception as ex:
            fail += 1
            print(f'   FAILED: {ex!r}  - this file was left unchanged')
            try: os.remove(target + '.pstmp')
            except OSError: pass
            if os.path.isfile(bak):
                shutil.copy2(bak, target)
    print()
    print(f'Done in {time.time() - t0:.0f}s: {ok} files patched, {fail} failed.')
    print(f'Original files are backed up in: {backup}')
    return fail == 0


def restore(game):
    cooked = os.path.join(game, 'BmGame', 'CookedPCConsole')
    backup = os.path.join(game, BACKUP_DIR)
    if not os.path.isdir(backup):
        print('No backup found - the PlayStation prompts are not installed.')
        return False
    n = 0
    for f in sorted(os.listdir(backup)):
        if f.lower().endswith('.upk'):
            shutil.copy2(os.path.join(backup, f), os.path.join(cooked, f))
            n += 1
    shutil.rmtree(backup, ignore_errors=True)
    print(f'Restored {n} original files. The game shows Xbox prompts again.')
    return True


def main():
    print('=' * 60)
    print('  PlayStation button prompts for Batman: Arkham City')
    print('=' * 60)
    print()
    args = [a for a in sys.argv[1:] if not a.startswith('-')]
    game = find_game(args[0]) if args else find_game(here())
    while not game:
        print('Could not find the game folder from where this program is.')
        print('Paste the game folder path (the one with BmGame and Binaries inside),')
        p = input('or drag the folder onto this window and press Enter: ').strip().lstrip('﻿ï»¿').strip().strip('"')
        if not p:
            return
        game = find_game(p)
    print(f'Game folder: {game}')
    print()
    while game_running():
        input('The game is running. Close it, then press Enter...')

    mode = 'restore' if '--restore' in sys.argv else 'install' if '--install' in sys.argv else None
    if not mode:
        installed = os.path.isdir(os.path.join(game, BACKUP_DIR))
        print('  1 = Install PlayStation prompts' + ('  (already installed - reapply)' if installed else ''))
        print('  2 = Restore original Xbox prompts')
        print()
        choice = input('Type 1 or 2 and press Enter: ').strip().lstrip('﻿ï»¿').strip()
        mode = {'1': 'install', '2': 'restore'}.get(choice)
        if not mode:
            return
        print()
    if mode == 'install':
        print('Patching... this takes 1-3 minutes.')
        print()
        install(game)
    else:
        restore(game)


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        pass
    except Exception:
        traceback.print_exc()
    if getattr(sys, 'frozen', False) and '--nopause' not in sys.argv:
        print()
        input('Press Enter to close.')
