
# Integrated xv6 configuration is read from conf/lab.mk.

-include conf/lab.mk

.DEFAULT_GOAL := all
.PHONY: all test-final test-full-fs test-net FORCE
all: kernel/kernel fs.img

test-final: all
	python3 tests/run_final.py --qemu "$(QEMU)" --cpus "$(CPUS)" --superpages "$(SUPERPAGES)" --pool "$(SUPERPAGE_COUNT)" --attack "$(ATTACK)" --mlfq "$(MLFQ)"

test-full-fs: all
	python3 tests/run_final.py --qemu "$(QEMU)" --cpus 1 --full-fs

# Task 2: boots with the Tulip NIC and checks UDP end to end (needs python3-pexpect).
test-net: all
	python3 tests/run_net.py --cpus "$(CPUS)" --log results/net.log

K=kernel
U=user

OBJS = $K/tulip.o $K/net.o \
  $K/entry.o \
  $K/kalloc.o \
  $K/string.o \
  $K/main.o \
  $K/vm.o \
  $K/proc.o \
  $K/swtch.o \
  $K/trampoline.o \
  $K/trap.o \
  $K/syscall.o \
  $K/sysproc.o \
  $K/bio.o \
  $K/fs.o \
  $K/log.o \
  $K/sleeplock.o \
  $K/file.o \
  $K/pipe.o \
  $K/exec.o \
  $K/sysfile.o \
  $K/kernelvec.o \
  $K/plic.o \
  $K/virtio_disk.o

OBJS_KCSAN = \
  $K/start.o \
  $K/console.o \
  $K/printf.o \
  $K/uart.o \
  $K/spinlock.o

ifdef KCSAN
OBJS_KCSAN += \
	$K/kcsan.o
endif

ifneq ($(filter $(LAB),lock final),)
OBJS += \
	$K/stats.o\
	$K/sprintf.o
endif


ifeq ($(LAB),net)
OBJS += \
	$K/e1000.o \
	$K/net.o \
	$K/pci.o
endif


# riscv64-unknown-elf- or riscv64-linux-gnu-
# perhaps in /opt/riscv/bin
#TOOLPREFIX = 

# Try to infer the correct TOOLPREFIX if not set
ifndef TOOLPREFIX
TOOLPREFIX := $(shell if riscv64-unknown-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-elf-'; \
	elif riscv64-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-elf-'; \
	elif riscv64-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-linux-gnu-'; \
	elif riscv64-unknown-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-linux-gnu-'; \
	else echo "***" 1>&2; \
	echo "*** Error: Couldn't find a riscv64 version of GCC/binutils." 1>&2; \
	echo "*** To turn off this error, run 'gmake TOOLPREFIX= ...'." 1>&2; \
	echo "***" 1>&2; exit 1; fi)
endif

QEMU ?= qemu-system-riscv64
MIN_QEMU_VERSION = 7.2

CC = $(TOOLPREFIX)gcc
AS = $(TOOLPREFIX)gas
LD = $(TOOLPREFIX)ld
OBJCOPY = $(TOOLPREFIX)objcopy
OBJDUMP = $(TOOLPREFIX)objdump

CFLAGS = -Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2

ifdef LAB
LABUPPER = $(shell echo $(LAB) | tr a-z A-Z)
XCFLAGS += -DSOL_$(LABUPPER) -DLAB_$(LABUPPER)
endif

ifeq ($(LAB),final)
ifeq ($(filter $(SUPERPAGES),0 1),)
$(error SUPERPAGES must be 0 or 1)
endif
ifeq ($(filter $(ATTACK),0 1),)
$(error ATTACK must be 0 or 1)
endif
XCFLAGS += -DLAB_LOCK -DLAB_PGTBL -DSOL_TRAPS -DLAB_UTIL -DLAB_MMAP
XCFLAGS += -DXV6_SUPERPAGES=$(SUPERPAGES) -DXV6_SUPERPAGE_COUNT=$(SUPERPAGE_COUNT)
# ATTACK=1 rebuilds the syscall lab's deliberately leaky kernel: freed pages
# keep their contents and sbrk() hands them out without zeroing, so the
# attack/secret exercise can be demonstrated. The default kernel stays safe.
XCFLAGS += -DXV6_ATTACK=$(ATTACK)
endif

ifeq ($(filter $(MLFQ),0 1),)
$(error MLFQ must be 0 or 1)
endif
XCFLAGS += -DXV6_MLFQ=$(MLFQ)
OBJS += $K/schedclass.o $K/rustmem.o

RUSTC ?= rustc
$K/rustmem.o: $K/rust/lib.rs
	$(RUSTC) --edition=2021 --target riscv64gc-unknown-none-elf --crate-type lib \
	  --emit=obj -C panic=abort -C force-frame-pointers=yes -O -o $@ $<

# Recompile on a config switch even when source timestamps stay the same.
.config-stamp: FORCE
	@printf '%s\n' '$(XCFLAGS)' > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv -f $@.tmp $@

CFLAGS += $(XCFLAGS)
CFLAGS += -MD
CFLAGS += -mcmodel=medany
CFLAGS += -ffreestanding
CFLAGS += -fno-common -nostdlib
CFLAGS += -fno-builtin-strncpy -fno-builtin-strncmp -fno-builtin-strlen -fno-builtin-memset
CFLAGS += -fno-builtin-memmove -fno-builtin-memcmp -fno-builtin-log -fno-builtin-bzero
CFLAGS += -fno-builtin-strchr -fno-builtin-exit -fno-builtin-malloc -fno-builtin-putc
CFLAGS += -fno-builtin-free
CFLAGS += -fno-builtin-memcpy -Wno-main
CFLAGS += -fno-builtin-printf -fno-builtin-fprintf -fno-builtin-vprintf
CFLAGS += -I.
CFLAGS += $(shell $(CC) -fno-stack-protector -E -x c /dev/null >/dev/null 2>&1 && echo -fno-stack-protector)

ifeq ($(LAB),net)
CFLAGS += -DNET_TESTS_PORT=$(SERVERPORT)
endif

ifdef KCSAN
CFLAGS += -DKCSAN
KCSANFLAG = -fsanitize=thread -fno-inline
endif

# Disable PIE when possible (for Ubuntu 16.10 toolchain)
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]no-pie'),)
CFLAGS += -fno-pie -no-pie
endif
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]nopie'),)
CFLAGS += -fno-pie -nopie
endif

LDFLAGS = -z max-page-size=4096

$K/kernel: $(OBJS) $(OBJS_KCSAN) $K/kernel.ld
	$(LD) $(LDFLAGS) -T $K/kernel.ld -o $K/kernel $(OBJS) $(OBJS_KCSAN)
	$(OBJDUMP) -S $K/kernel > $K/kernel.asm
	$(OBJDUMP) -t $K/kernel | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $K/kernel.sym
$(OBJS): EXTRAFLAG := $(KCSANFLAG)

$K/%.o: $K/%.c
	$(CC) $(CFLAGS) $(EXTRAFLAG) -c -o $@ $<

$K/%.o: $K/%.S
	$(CC) -g -c -o $@ $<

tags: $(OBJS)
	etags kernel/*.S kernel/*.c

ULIB = $U/ulib.o $U/usys.o $U/printf.o $U/umalloc.o

ifneq ($(filter $(LAB),lock final),)
ULIB += $U/statistics.o
endif

_%: %.o $(ULIB) $U/user.ld
	$(LD) $(LDFLAGS) -T $U/user.ld -o $@ $< $(ULIB)
	$(OBJDUMP) -S $@ > $*.asm
	$(OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $*.sym

$U/usys.S : $U/usys.pl
	perl $U/usys.pl > $U/usys.S

$U/usys.o : $U/usys.S .config-stamp
	$(CC) $(CFLAGS) -c -o $U/usys.o $U/usys.S

$U/_forktest: $U/forktest.o $(ULIB)
	# forktest has less library code linked in - needs to be small
	# in order to be able to max out the proc table.
	$(LD) $(LDFLAGS) -N -e main -Ttext 0 -o $U/_forktest $U/forktest.o $U/ulib.o $U/usys.o
	$(OBJDUMP) -S $U/_forktest > $U/forktest.asm

mkfs/mkfs: mkfs/mkfs.c $K/fs.h $K/param.h .config-stamp
	gcc $(XCFLAGS) -Werror -Wall -I. -o mkfs/mkfs mkfs/mkfs.c

# Prevent deletion of intermediate files, e.g. cat.o, after first build, so
# that disk image changes after first build are persistent until clean.  More
# details:
# http://www.gnu.org/software/make/manual/html_node/Chained-Rules.html
.PRECIOUS: %.o

UPROGS=$U/_rustmemtest $U/_udpcheck \
	$U/_cat\
	$U/_echo\
	$U/_forktest\
	$U/_grep\
	$U/_init\
	$U/_kill\
	$U/_ln\
	$U/_ls\
	$U/_mkdir\
	$U/_rm\
	$U/_sh\
	$U/_stressfs\
	$U/_usertests\
	$U/_grind\
	$U/_wc\
	$U/_zombie\
	$U/_logstress\
	$U/_forphan\
	$U/_dorphan\
	$U/_rwcopy\
	$U/_sleep\
	$U/_primes\
	$U/_sixfive\
	$U/_find\
	$U/_trace\
	$U/_sysinfotest\
	$U/_seclog\
	$U/_sbsecure\
	$U/_sandbox\
	$U/_sbtest\
	$U/_oscheck\
	$U/_vmmeta\
	$U/_sysstat

# Regression tests for fixes made during final integration (uses cpupin).
ifeq ($(LAB),final)
UPROGS += $U/_regress
endif

ifneq ($(filter $(LAB),syscall final),)
UPROGS += \
	$U/_attack\
	$U/_secret
endif

ifneq ($(filter $(LAB),lock final),)
UPROGS += \
	$U/_stats
endif

ifneq ($(filter $(LAB),traps final),)
UPROGS += \
	$U/_call\
	$U/_bttest\
	$U/_alarmtest
endif

ifeq ($(LAB),lazy)
UPROGS += \
	$U/_lazytests
endif

ifneq ($(filter $(LAB),cow final),)
UPROGS += \
	$U/_cowtest
endif

ifeq ($(LAB),thread)
UPROGS += \
	$U/_uthread

$U/uthread_switch.o : $U/uthread_switch.S
	$(CC) $(CFLAGS) -c -o $U/uthread_switch.o $U/uthread_switch.S

$U/_uthread: $U/uthread.o $U/uthread_switch.o $(ULIB)
	$(LD) $(LDFLAGS) -N -e main -Ttext 0 -o $U/_uthread $U/uthread.o $U/uthread_switch.o $(ULIB)
	$(OBJDUMP) -S $U/_uthread > $U/uthread.asm

ph: notxv6/ph.c
	gcc -o ph -g -O2 $(XCFLAGS) notxv6/ph.c -pthread

barrier: notxv6/barrier.c
	gcc -o barrier -g -O2 $(XCFLAGS) notxv6/barrier.c -pthread
endif

ifneq ($(filter $(LAB),pgtbl final),)
UPROGS += \
	$U/_pgtbltest
endif

ifneq ($(filter $(LAB),lock final),)
UPROGS += \
	$U/_kalloctest\
	$U/_rwlktest
ifeq ($(MLFQ),1)
UPROGS += $U/_schedtest $U/_starvetest
else
UPROGS += $U/_classtest
endif
endif

ifneq ($(filter $(LAB),fs final),)
UPROGS += \
	$U/_bigfile\
	$U/_symlinktest
endif


ifneq ($(filter $(LAB),mmap final),)
UPROGS += \
 $U/_mmaptest\
 $U/_mmapcowtest
endif

ifeq ($(LAB),net)
UPROGS += \
	$U/_nettest
endif

UEXTRA=
ifneq ($(filter $(LAB),util final),)
	UEXTRA += user/findtest.sh
	UEXTRA += user/sixfive.txt
	UPROGS += $U/_memdump
endif
# Script used by the syscall lab's sandbox tests (sandbox ... sh < exec.sh).
ifneq ($(filter $(LAB),syscall final),)
	UEXTRA += user/exec.sh
endif


fs.img: mkfs/mkfs README $(UEXTRA) $(UPROGS)
	mkfs/mkfs fs.img README $(UEXTRA) $(UPROGS)


$(OBJS) $(OBJS_KCSAN) $(ULIB) $(UPROGS:$U/_%=$U/%.o): .config-stamp

-include kernel/*.d user/*.d

clean:
	rm -rf *.tex *.dvi *.idx *.aux *.log *.ind *.ilg *.dSYM *.zip *.pcap \
	*/*.o */*.d */*.asm */*.sym \
	$K/kernel fs.img \
	mkfs/mkfs .gdbinit \
        $U/usys.S \
	$(UPROGS) $U/_schedtest $U/_starvetest $U/_classtest

# try to generate a unique GDB port
GDBPORT = $(shell expr `id -u` % 5000 + 25000)
# QEMU's gdb stub command line changed in 0.11
QEMUGDB = $(shell if $(QEMU) -help | grep -q '^-gdb'; \
	then echo "-gdb tcp::$(GDBPORT)"; \
	else echo "-s -p $(GDBPORT)"; fi)
ifndef CPUS
CPUS := 4
endif
ifeq ($(LAB),fs)
CPUS := 1
endif

FWDPORT1 = $(shell expr `id -u` % 5000 + 25999)
FWDPORT2 = $(shell expr `id -u` % 5000 + 30999)

QEMUOPTS = -machine virt -bios none -kernel $K/kernel -m 128M -smp $(CPUS) -nographic
QEMUOPTS += -global virtio-mmio.force-legacy=false
QEMUOPTS += -drive file=fs.img,if=none,format=raw,id=x0
QEMUOPTS += -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0

ifeq ($(LAB),net)
QEMUOPTS += -netdev user,id=net0,hostfwd=udp::$(FWDPORT1)-:2000,hostfwd=udp::$(FWDPORT2)-:2001 -object filter-dump,id=net0,netdev=net0,file=packets.pcap
QEMUOPTS += -device e1000,netdev=net0,bus=pcie.0
endif

# Keep the base image reproducible while running interactive experiments.
# 实验二仅在 qemu-net 目标接入网卡，普通 qemu 不占用端口。
.PHONY: qemu-net
qemu-net: check-qemu-version $K/kernel fs.img
	$(QEMU) $(QEMUOPTS) -snapshot -netdev user,id=n2,hostfwd=udp:127.0.0.1:32000-10.0.2.15:2000,hostfwd=udp:127.0.0.1:32001-10.0.2.15:2001 -device tulip,netdev=n2,bus=pcie.0,addr=0x4,mac=52:54:00:12:34:56

qemu: check-qemu-version $K/kernel fs.img
	$(QEMU) $(QEMUOPTS) -snapshot

# runs with existing fs.img, if present
qemu-fs: check-qemu-version $K/kernel fs.img
	$(QEMU) $(QEMUOPTS)

.gdbinit: .gdbinit.tmpl-riscv
	sed "s/:1234/:$(GDBPORT)/" < $^ > $@

qemu-gdb: $K/kernel .gdbinit fs.img
	@echo "*** Now run 'gdb' in another window." 1>&2
	$(QEMU) $(QEMUOPTS) -S $(QEMUGDB)

ifeq ($(LAB),net)
# try to generate a unique port for the echo server
SERVERPORT = $(shell expr `id -u` % 5000 + 25099)

endif

##
##  FOR testing lab grading script
##

ifneq ($(V),@)
GRADEFLAGS += -v
endif

print-gdbport:
	@echo $(GDBPORT)

grade: test-final
ifeq ($(LAB),final)
	@true
else
	@echo $(MAKE) clean
	@$(MAKE) clean || \
          (echo "'make clean' failed.  HINT: Do you have another running instance of xv6?" && exit 1)
	./grade-lab-$(LAB) $(GRADEFLAGS)
endif

##
## FOR submissions
##

submit-check:
	@if ! test -d .git; then \
		echo No .git directory, is this a git repository?; \
		false; \
	fi
	@if test "$$(git symbolic-ref HEAD)" != refs/heads/$(LAB); then \
		git branch; \
		read -p "You are not on the $(LAB) branch.  Hand-in the current branch? [y/N] " r; \
		test "$$r" = y; \
	fi
	@if ! git diff-files --quiet || ! git diff-index --quiet --cached HEAD; then \
		git status -s; \
		echo; \
		echo "You have uncomitted changes.  Please commit or stash them."; \
		false; \
	fi
	@if test -n "`git status -s`"; then \
		git status -s; \
		read -p "Untracked files will not be handed in.  Continue? [y/N] " r; \
		test "$$r" = y; \
	fi

zipball: clean submit-check
	git archive --verbose --format zip --output lab.zip HEAD

.PHONY: zipball clean grade submit-check check-qemu-version

QEMU_VERSION := $(shell $(QEMU) --version | head -n 1 | sed -E 's/^QEMU emulator version ([0-9]+\.[0-9]+)\..*/\1/')
check-qemu-version:
	@if [ "$(shell echo "$(QEMU_VERSION) >= $(MIN_QEMU_VERSION)" | bc)" -eq 0 ]; then \
		echo "ERROR: Need qemu version >= $(MIN_QEMU_VERSION)"; \
		exit 1; \
	fi

.PHONY: test-rust
test-rust:
	@set -e; binary=$$(mktemp); trap 'rm -f "$$binary"' EXIT; \
	  $(RUSTC) --edition=2021 --test kernel/rust/lib.rs -o "$$binary"; \
	  "$$binary"
