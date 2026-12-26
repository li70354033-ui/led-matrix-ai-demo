"""Offline B01 preview using the production engine. Run this file with Python.
Requires Tk and a host C compiler. No serial, network or Bluetooth access.
"""
from contextlib import contextmanager
from pathlib import Path
import argparse, subprocess, tempfile, time
if __package__:
    from .test_d1_snake import build
else:
    from test_d1_snake import build


@contextmanager
def simulator():
    with tempfile.TemporaryDirectory(prefix='d1-keyboard-') as tmp:
        binary=build(Path(tmp))
        with subprocess.Popen([str(binary),'keyboard'], text=True,
                              stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
            def tick(ms,online,mask):
                proc.stdin.write(f'{ms&0xffffffff} {int(online)} {mask}\n')
                proc.stdin.flush()
                msg=proc.stdout.readline().strip().split()
                if len(msg)!=4:
                    raise RuntimeError('Game core terminated')
                state,score,best,image=msg
                return state,int(score),int(best),bytes.fromhex(image)
            try:
                yield tick
            finally:
                proc.stdin.close()
                try:proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()


def check():
    with simulator() as tick:
        mask=[(False,0),(True,0),(True,16),(True,0),(True,1),
              (False,0),(True,16),(True,0),(True,16),(True,0)]
        states=[]
        for n,(online,keys) in enumerate(mask):
            s,score,best,frame=tick(n*100,online,keys)
            states.append(s)
            if len(frame)!=96 or score!=(0 if n<2 else 3) or best:
                raise RuntimeError((s,score,best))
        if states!=['find','ready','play','play','play','lost','pause','pause','play','play']:
            raise RuntimeError(states)
        print('C core and demo input stream OK')


def run():
    import tkinter as tk
    from tkinter import font
    with simulator() as tick:
        root=tk.Tk()
        root.title('D1-19D  /  MATRIX    ·    蓝牙贪吃蛇键盘模拟')
        root.configure(background='#f5f4ef')
        root.resizable(False,False)
        family='Microsoft YaHei UI' if 'Microsoft YaHei UI' in font.families() else 'TkDefaultFont'
        def label(parent,text,size=12,color='#232c24',bold=False):
            return tk.Label(parent,text=text,font=(family,size,'bold' if bold else 'normal'),
                            background='#f5f4ef',foreground=color,anchor='w')
        header=tk.Frame(root,background='#f5f4ef')
        header.pack(fill='x',padx=24,pady=19)
        label(header,'D1   /   MATRIX',16,'#bd401e',True).pack(side='left')
        label(header,'离线键盘模拟    ·    48 × 16',11,'#5b675e').pack(side='right')
        r=min(18,max(8,(root.winfo_screenwidth()-164)//48))
        pad=r
        view=tk.Canvas(root,width=50*r,height=18*r,bg='#181617',highlightthickness=0)
        view.pack(padx=24)
        leds=[]
        for y in range(16):
            for x in range(48):
                cx,cy=pad+r*(x+.5),pad+r*(y+.5)
                b=r*.33
                leds.append(view.create_oval(cx-b,cy-b,cx+b,cy+b,outline='',fill='#332e2d'))
        line=label(root,'',13,'#232c24',True)
        line.pack(fill='x',padx=24,pady=(15,7))
        instruction=label(root,'',11,'#ad4021')
        instruction.pack(fill='x',padx=24)
        label(root,'方向键转向    ·    A 开始或继续    ·    空格暂停    ·    C 模拟断连或重连    ·    Esc 退出',10,'#49534d').pack(fill='x',padx=24,pady=(12,22))
        keys={'up':1,'right':2,'down':4,'left':8,'a':16,'space':32}
        held=set()
        pulses=0
        online=True
        previous=None
        disconnected=False
        def down(e):
            nonlocal pulses,online,disconnected
            code=e.keysym.lower()
            if code=='escape':
                root.destroy()
                return
            if code in held:return
            held.add(code)
            if code=='c':
                online=not online
                pulses=0
                if not online:disconnected=True
            elif online:pulses |= keys.get(code,0)
        def up(e):
            held.discard(e.keysym.lower())
        def lost(e):
            nonlocal online,pulses,disconnected
            held.clear()
            online=False
            disconnected=True
            pulses=0
        root.bind('<KeyPress>',down)
        root.bind('<KeyRelease>',up)
        root.bind('<FocusOut>',lost)
        messages={'find':'搜索手柄','ready':'等待开始','play':'游戏中','pause':'已暂停',
                  'lost':'已断开','over':'游戏结束','won':'满盘通关'}
        def refresh():
            nonlocal previous,pulses,disconnected
            mask=pulses
            for code in held:mask|=keys.get(code,0)
            active=online and not disconnected
            disconnected=False
            pulses=0
            state,length,best,frame=tick(int(time.monotonic()*1000),active,mask)
            if frame!=previous:
                for j,value in enumerate(frame):
                    delta=255 if previous is None else value^previous[j]
                    for i in range(8):
                        bit=128>>i
                        if delta&bit:
                            view.itemconfigure(leds[j*8+i],fill='#ff4823' if value&bit else '#332e2d')
                previous=frame
            line.configure(text=f'{messages[state]}       长度 {length:02d}       最佳 {best:02d}')
            note='松开所有按键，再按 A 开始或继续。'
            if not active:note='模拟手柄已断开。按 C 重连，松开按键后按 A。'
            elif state=='play':note='每步 300 毫秒。闪烁方块是食物。'
            elif state in ('won','over'):note='按 A 重新开始。本次模拟中的纪录仅保留到关闭窗口。'
            instruction.configure(text=note)
            root.after(20,refresh)
        refresh()
        root.mainloop()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check',action='store_true',help='test compiler and frame stream without opening a window')
    if parser.parse_args().check:check()
    else:run()
