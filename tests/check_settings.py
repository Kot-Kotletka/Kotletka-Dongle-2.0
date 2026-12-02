"""Run selected cold-init, management and stock CLI functions from the actual
linked images. Simulated nRF registers and synthetic flash, never device IO.
Does not model power supply, peripheral timings or RF delivery."""
from pathlib import Path
import hashlib,json,struct,sys,unittest,zlib
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from elf32 import Elf32
from native_elf import NativeArm
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_PC,UC_ARM_REG_LR

A,B=0x54000,0x55000
PTR=0x20035000
PHYSICAL=(0x12345678,0xabcdef01)
OPTIONS=0x013d;AUTO=0x80000000

def words(*xs):return struct.pack('<'+'I'*len(xs),*xs)
def record(seq,board=0,dbm=8,opt=OPTIONS,flags=0,addr=(0,0),role=0):
    pre=words(0x32464357,seq,(board<<8)|((dbm&255)<<16)|role,opt,*([0]*6),*addr,flags,0)
    crc=zlib.crc32(pre)
    return pre+words(crc,crc^0xffffffff)
def get(m,n,size=4):
    return int.from_bytes(m.uc.mem_read(m.address(n),size),'little')
def flash(m):return bytes(m.uc.mem_read(0x53000,0x6000)),bytes(m.uc.mem_read(0xd9000,0x2000))

def boot(elf,retained=None,pages=None):
    m=NativeArm(elf)
    m.uc.mem_map(0x10000000,0x2000)
    m.uc.mem_map(0x40000000,0x30000)
    m.uc.mem_map(0x50000000,0x1000)
    m.uc.mem_write(0x10000010,words(4096,256));m.uc.mem_write(0x100000a4,words(*PHYSICAL))
    conf,keys=retained if retained else (b'\xff'*0x6000,b'\xff'*0x2000)
    m.uc.mem_write(0x53000,conf);m.uc.mem_write(0xd9000,keys)
    for ptr,b in (pages or {}).items():m.uc.mem_write(ptr,b)
    before=flash(m);m.call('cat_runtime_boot',instruction_limit=3000000)
    if flash(m)!=before:raise AssertionError('A normal boot wrote fixture flash')
    return m

def cfg(m):
    return struct.unpack('<24I',m.uc.mem_read(m.call('cat_config_current'),96))
def sync(m):
    m.call('cat_sync_report',PTR);return bytes(m.uc.mem_read(PTR,64))
def command(m,c,data):
    m.uc.mem_write(PTR,data);return m.call('cat_control_set',c,PTR,len(data))
def cli(m,cmd,value=None):
    cli,ctx,av,txt=0x20036000,0x20036100,0x20036400,0x20036500
    assert m.elf.symbols['__bss_end__'].value<cli
    m.uc.mem_write(cli,words(0,0,ctx));m.uc.mem_write(ctx,bytes(432));m.uc.mem_write(av,words(txt,txt+32,0))
    m.uc.mem_write(txt,cmd.encode()+b'\0')
    if value is not None:m.uc.mem_write(txt+32,str(value).encode()+b'\0')
    pr=m.address('nrf_cli_fprintf')&~1
    # Only terminal output is stubbed. The handler, parser and state writes are real.
    h=m.uc.hook_add(UC_HOOK_CODE,lambda uc,at,size,user:uc.reg_write(UC_ARM_REG_PC,uc.reg_read(UC_ARM_REG_LR)),begin=pr,end=pr)
    try:m.call('stock_cli_'+cmd,cli,1 if value is None else 2,av)
    finally:m.uc.hook_del(h)
def tune(m):
    return get(m,'m_steering_target'),get(m,'m_steering_enabled',1),get(m,'m_ack_timing_fix',1),get(m,'m_soft_window_close_fix',1)

class Settings(unittest.TestCase):
    def test_all_built_images(self):
        pins=json.loads((ROOT/'reference/builds.json').read_bytes())
        for profile,suffix in (('usb','USB'),('nano','NANO'),('holyiot','HOLYIOT21017')):
            with self.subTest(profile=profile):
                base=ROOT/'build'/profile;stem='CAT_1.4.27_'+suffix
                for name,sha in pins[profile]['images'].items():
                    self.assertEqual(hashlib.sha256((base/name).read_bytes()).hexdigest(),sha,name)
                self.assertEqual(hashlib.sha256((base/(stem+'.elf')).read_bytes()).hexdigest(),pins[profile]['elf_sha256'])
                self.check_profile(Elf32(base/(stem+'.elf')))

    def check_profile(self,elf):
        m=boot(elf);v=cfg(m);self.assertEqual((v[1],v[2],v[3],v[16],v[17],v[18],v[20:24]),
              (0,8<<16,OPTIONS,0,0,0,(*PHYSICAL,*PHYSICAL)))
        self.assertEqual((get(m,'m_tx_power_default'),get(m,'m_tx_power_on_time')),(8,8))
        self.assertEqual((sync(m)[9:11],m.call('cat_sync_plan_status')&15),(b'\0\0',0))
        self.assertEqual(tune(m),(200,1,0,0))
        self.assertEqual(get(m,'air_pairing_enabled',1),0)
        self.assertEqual(m.call('cat_radio_rx_mask',4),1)
        m.write('air_pairing_enabled',1,1);self.assertEqual(m.call('cat_radio_rx_mask',4),4)
        self.assertEqual([k for k in range(-128,128) if m.call('cat_power_valid',k&0xffffffff)],
                         [-40,-20,-16,-12,-8,-4,0,2,3,4,5,6,7,8])
        for ch,expect in [(0,0),(13,8),(25,8),(32,0),(63,8),(64,0),(65,8)]:
            m.uc.mem_write(0x40001508,words(ch));m.call('cat_power_radio_write',8)
            self.assertEqual(int.from_bytes(m.uc.mem_read(0x4000150c,4),'little'),expect)
        self.assertEqual(flash(m),(b'\xff'*0x6000,b'\xff'*0x2000))

        opt=OPTIONS|AUTO|(750<<16)|(14<<27);addr=(0x11223344,0xaabbccdd)
        stored=record(8,1,4,opt,3,addr);m=boot(elf,pages={A:record(7),B:stored,0xd9000:b'synthetic-key-page-sentinel'})
        v=cfg(m);self.assertEqual((v[1],v[2],v[3],v[16],v[17],v[18],v[22:24]),(8,(4<<16)|256,opt,B,1,0,addr))
        aa=sync(m);self.assertEqual((aa[9],aa[10],int.from_bytes(aa[11:13],'little'),aa[13]&4,m.call('cat_sync_plan_status')&15),(3,0,750,0,14))
        pre=flash(m);self.assertEqual(command(m,0xaa,b'\0'),1)
        self.assertEqual(sync(m)[9:11],b'\0\0');self.assertEqual(cfg(m)[3],opt)
        for cmd in ('rack','rwindow','rsteer'):cli(m,cmd)
        cli(m,'rtarget',248);self.assertEqual(tune(m),(248,0,1,1));cli(m,'rtarget',1501)
        self.assertEqual(tune(m),(248,0,1,1))
        self.assertEqual(command(m,0xc2,b'\2\6'),1);self.assertEqual(m.call('cat_diag_selected'),6)
        self.assertEqual(m.call('cat_options_valid',OPTIONS|AUTO|(800<<16)),0)
        self.assertEqual(flash(m),pre)
        # Only flash crosses this boundary. No pre-reset RAM is copied.
        r=boot(elf,retained=flash(m));self.assertEqual(tune(r),(200,1,0,0))
        self.assertEqual((cfg(r)[3],cfg(r)[22:24],get(r,'m_tx_power_default'),sync(r)[9:11],r.call('cat_diag_selected')),
                         (opt,addr,4,b'\3\0',0))
        self.assertEqual(r.call('cat_sync_plan_status')&15,14)
        self.assertEqual(flash(r),pre)
        damaged=stored[:-1]+bytes([stored[-1]^1])
        v=cfg(boot(elf,pages={A:record(7),B:damaged}));self.assertEqual((v[1],v[16],v[22:24]),(7,A,PHYSICAL))
        m=boot(elf,pages={A:record(3),B:record(4,role=1)})
        self.assertEqual(m.call('cat_runtime_radio_allowed'),0)

if __name__=='__main__':unittest.main(verbosity=2)
