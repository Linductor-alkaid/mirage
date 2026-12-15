"""DEC-152/153: managed vision and settings in private XDG/DBus/Xvfb; no network or capture grant."""
import argparse
import ctypes
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import time
from native_conversation_acceptance import Wire, stop
from native_desktop_launch import AdoptedProcess, adopt_remaining, start_watcher


def session(args):
    from Xlib import display, X, XK, Xatom
    from Xlib.ext import xtest
    from PIL import Image
    assert os.environ.get('MIRAGE_ACCEPTANCE_PRIVATE_SESSION') == '1'
    assert ctypes.CDLL(None).prctl(36, 1, 0, 0, 0) == 0
    env = os.environ.copy()
    children, checks = [], []
    wire, window = None, None
    settings = Path(env['XDG_CONFIG_HOME']) / 'mirage/service.json'
    settings.parent.mkdir(mode=0o700)
    settings.write_text(json.dumps(dict(schema=1, vision=dict(ocr_manifest=''),
                                       model=dict(enabled=False, display_name='选帧设置验收'))))
    endpoint = str(Path(env['XDG_RUNTIME_DIR']) / 'mirage/mirage-service.sock')
    def check(name, passed):
        checks.append(dict(name=name, passed=bool(passed)))
        (args.output / 'report.json').write_text(json.dumps(checks, ensure_ascii=False, indent=2)+'\n')
        print(name + ': ' + ('PASS' if passed else 'FAIL'), flush=True)
        assert passed, name
    def wait(fn, predicate=bool):
        end = time.monotonic() + 15
        while time.monotonic() < end:
            value = fn()
            if predicate(value):
                return value
            time.sleep(.05)
        raise TimeoutError('private temporal settings condition')
    def launch(extra=()):
        result = subprocess.run([str(args.build/'apps/mirage'), 'start', '--tray', str(args.build/'apps/tray/mirage-tray'), '--shell', str(args.build/'apps/native/mirage-native'), *extra], env=env,
                                capture_output=True, text=True, timeout=25)
        (args.output/'startup-last.log').write_text(result.stdout+result.stderr)
        check('private product starts', result.returncode == 0)
        client = Wire(endpoint)
        owner = client.call('product.control', action='status', exit_epoch=0)
        children.extend([AdoptedProcess(owner['frontend_pid'])])
        parent = int(Path(f"/proc/{owner['frontend_pid']}/stat").read_text().split(') ',1)[1].split()[1])
        children.append(AdoptedProcess(parent))
        return client, owner
    def quit_product():
        nonlocal wire
        wire.call('product.control', action='quit', exit_epoch=0)
        wire.sock.close()
        wire = None
        wait(lambda: not Path(endpoint).exists())
        # The listener closes before workflow storage and the tray finish shutting down.
        for process in children[-2:]:
            process.wait(timeout=15)
    try:
        start_watcher(env, children, args.output)
        wire, owner = launch()
        config = wire.call('vision.get')
        check('default off and capability is available', config['temporal_motion'] is False and
              config['active_temporal_motion'] is False and config['temporal_motion_supported'])
        check('historical empty path cannot disable bundled vision', config['vision_running'] and
              config['active_manifest'] == str(args.build/'share/mirage/vision/ppocrv5-mobile-v1/manifest.json') and
              not config['restart_required'])
        D = display.Display()
        root = D.screen().root
        def locate(pid):
            for w in root.query_tree().children:
                prop = w.get_full_property(D.intern_atom('_NET_WM_PID'), Xatom.CARDINAL)
                if prop and prop.value[0] == pid and w.get_attributes().map_state == X.IsViewable:
                    return w
        def key(name, ctrl=False):
            if ctrl: xtest.fake_input(D, X.KeyPress, D.keysym_to_keycode(XK.string_to_keysym('Control_L')))
            code = D.keysym_to_keycode(XK.string_to_keysym(name))
            xtest.fake_input(D, X.KeyPress, code)
            xtest.fake_input(D, X.KeyRelease, code)
            if ctrl: xtest.fake_input(D, X.KeyRelease, D.keysym_to_keycode(XK.string_to_keysym('Control_L')))
            D.sync(); time.sleep(.2)
        def click(x,y):
            origin = root.translate_coords(window,0,0)
            xtest.fake_input(D,X.MotionNotify,x=origin.x+x,y=origin.y+y)
            xtest.fake_input(D,X.ButtonPress,1); xtest.fake_input(D,X.ButtonRelease,1)
            D.sync(); time.sleep(.25)
        def show(owner):
            nonlocal window
            window = wait(lambda: locate(owner['frontend_pid']))
            window.configure(x=10,y=10,width=1180,height=820)
            window.set_input_focus(X.RevertToParent,X.CurrentTime)
            D.sync(); time.sleep(.5)
            if not (args.output/'workspace-workflow-light.png').exists():
                capture('workspace-chat-light')
                click(180,94)
                capture('workspace-workflow-light')
                click(70,94)
            key('comma',ctrl=True); click(100,282); time.sleep(.5)
        def capture(name):
            time.sleep(.3)
            g=window.get_geometry()
            raw=window.get_image(0,0,g.width,g.height,X.ZPixmap,0xffffffff)
            Image.frombytes('RGB',(g.width,g.height),raw.data,'raw','BGRX').save(args.output/(name+'.png'))
        show(owner)
        capture('off-light')
        # Re-entering settings must read external preference changes without a reload button.
        wire.call('vision.set',temporal_motion=True)
        click(100,170); click(100,282)
        click(1096,164)
        config=wait(lambda: wire.call('vision.get'),lambda c:c['temporal_motion'] is False)
        check('page entry refreshes confirmed value automatically', not config['restart_required'])
        # Force an atomic persistence rejection in this private service only.
        # Verify both error feedback and a rolled-back switch, then retry normally.
        click(600,110)
        def pixels(x,y,w,h):
            return window.get_image(x,y,w,h,X.ZPixmap,0xffffffff).data
        off_track=pixels(1080,155,32,18)
        before_notice=pixels(320,252,800,44)
        parent=int(Path(f"/proc/{owner['frontend_pid']}/stat").read_text().split(') ',1)[1].split()[1])
        blocker=settings.with_name(settings.name+'.tmp.'+str(parent))
        before=settings.read_text()
        blocker.write_text('occupied')
        try:
            click(1096,164); click(600,110)
            wait(lambda: pixels(1080,155,32,18)==off_track and pixels(320,252,800,44)!=before_notice)
            check('failed auto-save restores switch and preserves file', settings.read_text()==before and
                  wire.call('vision.get')['temporal_motion'] is False)
            capture('save-error-light')
        finally:
            blocker.unlink(missing_ok=True)
        click(1096,164)
        config=wait(lambda: wire.call('vision.get'),lambda c:c['temporal_motion'] is True)
        check('native toggle auto-saves and requires restart', config['restart_required'] and not config['active_temporal_motion'])
        check('saved setting preserves unrelated model', json.loads(settings.read_text())['model']['display_name']=='选帧设置验收')
        quit_product()
        wire,owner=launch()
        config=wire.call('vision.get')
        check('normal restart consumes saved on', config['temporal_motion'] and config['active_temporal_motion'] and not config['restart_required'])
        show(owner)
        capture('on-light')
        click(100,170); click(1040,188); click(100,282)
        capture('on-dark')
        window.configure(width=860,height=620); D.sync(); time.sleep(.4)
        capture('on-min-dark')
        window.configure(width=1180,height=820); D.sync(); time.sleep(.3)
        click(100,170); click(944,188); click(100,282)
        window.configure(width=860,height=620); D.sync(); time.sleep(.4)
        capture('on-min-light')
        window.configure(width=1180,height=820); D.sync(); time.sleep(.4)
        click(1096,164)
        config=wait(lambda: wire.call('vision.get'),lambda c:c['temporal_motion'] is False)
        check('native switch off auto-saves pending state', config['restart_required'] and config['active_temporal_motion'])
        quit_product()
        wire,owner=launch()
        config=wire.call('vision.get')
        check('normal restart consumes saved off', not config['temporal_motion'] and not config['active_temporal_motion'] and not config['restart_required'])
        # Managed products reject path changes, including old clients' empty disable.
        for path in ('', '/tmp/foreign-vision.json'):
            before = settings.read_text()
            try:
                wire.call('vision.set', ocr_manifest=path)
                rejected = False
            except RuntimeError:
                rejected = True
            check('managed IPC rejects resource override '+repr(path), rejected and settings.read_text()==before)
        wire.call('vision.set',temporal_motion=True)
        check('preference save preserves historical path', json.loads(settings.read_text())['vision']['ocr_manifest']=='')
        quit_product()
        old = json.loads(settings.read_text())
        old['vision']['ocr_manifest']='/tmp/foreign-vision.json'
        settings.write_text(json.dumps(old))
        wire,owner=launch()
        config=wire.call('vision.get')
        check('historical custom path cannot replace bundled vision', config['vision_running'] and
              config['active_manifest']==str(args.build/'share/mirage/vision/ppocrv5-mobile-v1/manifest.json') and
              config['active_temporal_motion'] and not config['restart_required'])
        quit_product()
        wire,owner=launch(('--ocr-manifest','',))
        # The override must not implicitly reset the temporal preference.
        config=wire.call('vision.get')
        check('explicit developer override still independent from preference', config['active_temporal_motion'] and
              not config['vision_running'] and config['active_manifest']=='')
        quit_product()
        # Damage only a fresh private install copy. The actual build and user files stay intact.
        with tempfile.TemporaryDirectory(prefix='mirage-managed-package-') as package:
            prefix=Path(package)
            (prefix/'bin').mkdir()
            tray=prefix/'bin/mirage-tray'
            shutil.copy2(args.build/'apps/tray/mirage-tray',tray)
            resources=prefix/'share/mirage/vision/ppocrv5-mobile-v1'
            shutil.copytree(args.build/'share/mirage/vision/ppocrv5-mobile-v1',resources)
            artifact=resources/'rec_bin'
            original=artifact.read_bytes()
            for failure in ('corrupt','missing'):
                if failure=='corrupt':
                    artifact.write_bytes(bytes([original[0]^1])+original[1:])
                else:
                    artifact.unlink()
                result=subprocess.run([str(tray),'--no-shell'],env=env,capture_output=True,text=True,timeout=15)
                (args.output/('package-'+failure+'.log')).write_text(result.stdout+result.stderr)
                check(failure+' packaged resources refuse startup with repair guidance', result.returncode != 0 and
                      '修复或重新安装 Mirage' in result.stderr and not Path(endpoint).exists())
    except Exception:
        if window:
            try: capture('failure')
            except Exception: pass
        raise
    finally:
        if wire: wire.sock.close()
        adopt_remaining(args.build,env,children)
        stop(children)


def main():
    p=argparse.ArgumentParser()
    p.add_argument('--build',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--session',action='store_true')
    args=p.parse_args(); args.build=args.build.resolve(); args.output=args.output.resolve()
    args.output.mkdir(parents=True,exist_ok=True)
    if args.session:
        session(args); return
    with tempfile.TemporaryDirectory(prefix='mirage-temporal-settings-') as tmp:
        env=os.environ.copy()
        for name,folder in [('XDG_RUNTIME_DIR','run'),('XDG_CONFIG_HOME','config'),('XDG_STATE_HOME','state'),('XDG_DATA_HOME','data')]:
            path=Path(tmp)/folder; path.mkdir(mode=0o700); env[name]=str(path)
        env.pop('MIRAGE_NATIVE_SOCKET',None); env.pop('MIRAGE_TRAY_SOCKET',None)
        env.pop('WAYLAND_DISPLAY',None)
        env['MIRAGE_ACCEPTANCE_PRIVATE_SESSION']='1'; env['LC_ALL']='C.UTF-8'; env['XDG_SESSION_TYPE']='x11'
        read_fd,write_fd=os.pipe()
        xvfb=subprocess.Popen(['Xvfb','-displayfd',str(write_fd),'-screen','0','1500x1000x24','-nolisten','tcp'],pass_fds=(write_fd,),stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        os.close(write_fd)
        try:
            assert select.select([read_fd],[],[],5)[0]
            env['DISPLAY']=':'+os.read(read_fd,32).decode().strip()
            subprocess.run(['dbus-run-session','--',sys.executable,__file__,'--session','--build',str(args.build),'--output',str(args.output)],env=env,check=True,timeout=150)
        finally:
            os.close(read_fd); xvfb.terminate(); xvfb.wait(timeout=5)


if __name__=='__main__': main()
