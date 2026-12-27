#include "state.h"
#include "md.h"
void MD::state(StateIO& s) {
    M68K& c = cpu;
    s.io(c.d); s.io(c.a); s.io(c.usp); s.io(c.ssp); s.io(c.pc); s.io(c.sr); s.io(c.ir); s.io(c.ipc); s.io(c.ipl);
    s.io(c.nmi_pending); s.io(c.stopped); s.io(c.halted); s.io(c.trace_pending); s.io(c.cyc);
    Z80Bus* bus = z80.bus; s.io(z80); z80.bus = bus;
    s.io(t); s.io(next); s.io(frame); s.io(line); s.io(line_t); s.io(line_drawn); s.io(line_hblank); s.io(irq_next);
    s.io(ram); s.io(zram); s.io(zt); s.io(z80_busreq); s.io(z80_reset); s.io(zbank); s.io(z80_irq_line); s.io(z80_irq_end);
    s.io(ym); s.io(psg); s.io(vdp); s.io(pad); s.io(io_ext_data); s.io(io_ext_ctrl);
    sound.state(s);
}
