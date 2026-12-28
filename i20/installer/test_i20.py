#!/usr/bin/env python3
"""Host-only QNX drive simulation. Reference files are non-executable fixture data."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile
import make_i20 as m

TEST = 'I20TEST'
BACK = 'I20BACK'
BANNER = b'CIC_L6_Release B1003-500-0947B Build 51 - Rev:34870(+LC)  2009/11/13 10:23:35\0'


class I20(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(dir=m.ROOT)
        helper = Path(cls.tmp.name)/'helper-host'
        subprocess.run(['cc', '-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-I',m.REPO/'tools',m.ROOT/'i20_helper.c', '-o', helper], check=True)
        if m.REF:
            m.reference()
            with zipfile.ZipFile(m.REF) as z:
                cls.ref = {n:z.read('SDATA/'+n) for n, _ in m.REFERENCE.values()}
        else:
            if os.environ.get('I20_USE_OUTPUT') == '1':
                raise ValueError('Set I20_REFERENCE to verify release ZIPs with the matching reference data')
            cls.ref = {name:(b'fixture-'+name.encode()) for name,_ in m.REFERENCE.values()}
            cls.ref['SDPlugin.manifest'] += b'<id>0</id>'
            old_ids = m.IDS
            cls.addClassCleanup(setattr, m, 'IDS', old_ids)
            m.IDS = {key:m.fingerprint(cls.ref[name]) for key, (name,_) in m.REFERENCE.items()}
        cls.old = cls.ref[m.CORE]
        cls.new = b'I20T1' * 23679
        cls.archives = {}
        for role, label in ((TEST,'Test'),(BACK,'Rollback')):
            if os.environ.get('I20_USE_OUTPUT') == '1':
                archive = m.OUT/f'BMW-CIC-SportData-B1003-{m.VERSION}-{label}.zip'
                with zipfile.ZipFile(archive) as z:
                    cls.archives[role] = {f:z.read(f) for f in z.namelist()}
                if role == TEST:
                    cls.new = cls.archives[role][role+'/'+m.CORE]
                assert cls.archives[role] == m.files(cls.new, (m.BUILD/'sdata_helper').read_bytes(),role)
                cls.archives[role][role+'/sdata_helper'] = helper.read_bytes()
            else:
                cls.archives[role] = m.files(cls.new, helper.read_bytes(), role)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        td = tempfile.TemporaryDirectory(dir=self.tmp.name)
        self.addCleanup(td.cleanup)
        s = self.s = Path(td.name)
        self.nor = s/'mnt/EFS_RO'
        self.sdp = self.nor/'Hmi/data/ro/Plugins/SDP'
        self.hdd = s/'mnt/hbdebug/sdata'
        self.live = self.hdd/m.CORE
        self.orig = self.hdd/(m.CORE+'.pre-I20T1')
        self.usb = s/'fs/usb0'
        self.flag = s/'tmp/sdata_i20'
        for d in (self.sdp,self.hdd,s/'dev',s/'etc',s/'mnt/hbdata',s/'tmp',s/'bin',self.usb):
            d.mkdir(parents=True)
        (s/'dev/fs0').write_bytes(bytes(4092)+BANNER)
        (s/'etc/L6Version.txt').write_bytes(b' I09466A\r\n')
        (s/'mnt/hbdata/.version').write_bytes(b'LxH_A_E08354A_CL4312|1.11.9\r\n')
        self.live.write_bytes(self.old)
        for n in ('SDPlugin.xml','SDPlugin.so','SDPlugin.manifest'):
            (self.sdp/n).write_bytes(self.ref[n].replace(b'<id>0</id>', b'<id>137</id>') if n.endswith('manifest') else self.ref[n])
        for n in ['sdata.log','shim.log','probe_hits.txt','poll_bg.cfg','lang.cfg','pid_map.ini', 'native_try.lock','split_bar.cfg','top_bar.cfg']:
            (self.hdd/n).write_bytes(b'2\n' if n=='native_try.lock' else b'prior-'+n.encode())
        (self.sdp.parent/'CPL').mkdir()
        (self.sdp.parent/'CPL/CPPlugin.so').write_bytes(b'other plugin')
        for name,body in [('sync','exit 0'),('mv','if [ "$INJECT" = rename ] && [ "$3" = "$LIVE" ]; then exit 1; fi\nexec /bin/mv "$@"'),
                          ('cp','case "$INJECT:$2" in\nbackup:*/original|stage:*/next|export:*/sdata.log.new) echo partial > "$2"; exit 1;;\nesac\nexec /bin/cp "$@"')]:
            f=s/'bin'/name
            f.write_text('#!/bin/sh\n'+body+'\n'); f.chmod(0o755)

    def protected(self):
        return {f:f.read_bytes() for f in (self.s/'mnt').rglob('*') if f.is_file() and f not in (self.live, self.orig)}

    def sandbox(self, data):
        text = re.sub('^PATH=.*$', '', data.decode(),flags=re.M)
        for old in ('/fs/usb','/tmp/sdata_i20','/dev/fs0','/usr/Hmi/bin/HmiMain','/etc/L6Version.txt','/mnt/'):
            text = text.replace(old,str(self.s)+old)
        text = text.replace('/bin/ksh',shutil.which('ksh'))
        return text

    def simulate(self, role, expected, fault='', add=None):
        self.assertTrue(self.usb.is_relative_to(self.s) if hasattr(self.usb,'is_relative_to') else self.s in self.usb.parents)
        for f in list(self.usb.iterdir()):
            if f.is_dir(): shutil.rmtree(f)
            else: f.unlink()
        items = self.archives[role]
        entry=self.sandbox(m.transform(items['copie_scr.sh']))
        for path,data in items.items():
            f=self.usb/path
            f.parent.mkdir(exist_ok=True,parents=True)
            f.write_bytes(self.sandbox(data).encode() if path.endswith('install.sh') else data)
        if add: add(self.usb/role)
        env={**os.environ,'PATH':str(self.s/'bin')+':/bin:/usr/bin:/usr/sbin:/sbin','INJECT':fault,'LIVE':str(self.live)}
        protected=self.protected()
        proc=subprocess.run([shutil.which('ksh')], input=entry,text=True,capture_output=True,timeout=12,env=env,cwd=self.s)
        log=(self.usb/'SDATA_INSTALL.log').read_text() if (self.usb/'SDATA_INSTALL.log').exists() else ''
        status=(self.usb/'SD116.TXT').read_text()
        desc=log+status+proc.stdout+proc.stderr
        self.assertIn(expected,status,desc)
        self.assertEqual(proc.returncode==0, not expected.startswith('FAIL_'),desc)
        self.assertEqual('HOST_DRY_RUN_SYSREBOOT' in log,expected.endswith('REBOOTING'),desc)
        self.assertEqual(protected,self.protected())
        self.assertFalse(self.flag.exists())
        self.assertFalse(list(self.hdd.glob('.i20-*')))
        return status

    def test_lifecycle(self):
        self.simulate(TEST,'INSTALLED_REBOOTING')
        self.assertEqual(self.orig.read_bytes(),self.old)
        self.assertEqual(self.live.read_bytes(),self.new)
        self.assertIn('EXPORTED SDATA_EXPORT/sdata.log',self.simulate(TEST,'UP_TO_DATE_NO_REBOOT'))
        self.assertEqual((self.usb/'SDATA_EXPORT/sdata.log').read_bytes(),b'prior-sdata.log')
        self.assertIn('EXPORT_RETRY SDATA_EXPORT/sdata.log',self.simulate(TEST,'UP_TO_DATE_NO_REBOOT',fault='export'))
        self.simulate(BACK,'RESTORED_REBOOTING')
        self.assertEqual(self.live.read_bytes(), self.old)
        self.simulate(BACK,'UP_TO_DATE_NO_REBOOT')
        self.simulate(TEST,'NO_REBOOT_FLAG',add=lambda f: (f/'noreboot.off').touch())
        self.assertEqual(self.live.read_bytes(),self.new)
        self.assertEqual(self.orig.read_bytes(),self.old)

    def test_failures_never_clobber(self):
        self.simulate(TEST,'FAIL_BACKUP',fault='backup')
        self.assertFalse(self.orig.exists())
        self.simulate(TEST,'FAIL_STAGE',fault='stage')
        self.assertEqual(self.orig.read_bytes(),self.old)
        self.simulate(TEST,'FAIL_RENAME',fault='rename')
        self.assertEqual(self.live.read_bytes(),self.old)
        self.simulate(TEST,'INSTALLED_REBOOTING')
        self.simulate(BACK,'FAIL_RENAME',fault='rename')
        self.assertEqual(self.live.read_bytes(),self.new)
        self.orig.write_bytes(b'wrong preexisting backup')
        for role in (TEST, BACK):
            self.simulate(role,'FAIL_BACKUP')
            self.assertEqual(self.orig.read_bytes(),b'wrong preexisting backup')
        self.orig.unlink()
        self.simulate(BACK,'FAIL_BACKUP_MISSING')
        self.assertEqual(self.live.read_bytes(),self.new)

    def test_wrong_vehicle_and_payload(self):
        for f,error in ((self.s/'dev/fs0','HMI'),(self.s/'etc/L6Version.txt','L6'),(self.s/'mnt/hbdata/.version','HBDATA'),
                        (self.sdp/'SDPlugin.xml','XML'),(self.sdp/'SDPlugin.so','SHIM'),(self.sdp/'SDPlugin.manifest','MANIFEST'),(self.live,'CORE')):
            data=f.read_bytes()
            f.write_bytes(data[:5]+b'X'+data[6:] if error!='HMI' else BANNER.replace(b'51 ',b'510 '))
            before=self.live.read_bytes()
            self.simulate(TEST,'FAIL_'+error)
            self.assertEqual(self.live.read_bytes(),before)
            f.write_bytes(data)
        self.simulate(TEST,'FAIL_PAYLOAD',add=lambda f: (f/m.CORE).write_bytes(self.new[:-1]+bytes([self.new[-1]^1])))
        self.simulate(TEST,'FAIL_LAYOUT',add=lambda f: (f.parent/BACK).mkdir())
        self.assertFalse(self.orig.exists())
        self.assertEqual(self.live.read_bytes(),self.old)

    def test_mixed_usb_and_manifest(self):
        mf=self.sdp/'SDPlugin.manifest'
        mf.write_bytes(self.ref[mf.name])
        self.simulate(BACK,'UP_TO_DATE_NO_REBOOT')
        extra=self.s/'fs/usb1'
        extra.mkdir()
        (extra/'copie_scr.sh').write_bytes(b'second')
        self.simulate(TEST,'FAIL_MULTIPLE_USB')
        self.assertEqual(self.live.read_bytes(),self.old)


if __name__ == '__main__':
    unittest.main(verbosity=2)
