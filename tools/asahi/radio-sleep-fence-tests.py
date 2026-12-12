#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import re
import resource
import signal
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "drivers/pci/controller/pcie-apple-radio.c").read_text()


def function(name):
    m = re.search(r"^(?:static )?int " + name + r"\([^;]+?\{.*?\n\}", source, re.M | re.S)
    assert m, name
    return m.group()


# Use the same fake PCI functions for the endpoint receipts and the BME fence.
RECEIPTS = r'''
typedef uint64_t u64;
#define smp_load_acquire(p) (*(p))
#define smp_store_release(p, v) (*(p) = (v))
#define ARRAY_SIZE(a) ((int)(sizeof(a) / sizeof(*(a))))
#define current 1
#define irqs_disabled() false
#define dev_err(...) ((void)0)
#define mutex_lock(p) assert(!(*(p))++)
#define mutex_unlock(p) assert((*(p))-- == 1)
enum { APPLE_RADIO_OPEN, APPLE_RADIO_SEALING, APPLE_RADIO_SEALED, APPLE_RADIO_FAILED };
struct apple_pcie { int lock; bool radio_writers, radio_closed; };
struct apple_radio_sleep {
	struct apple_radio_function fn[2];
	struct apple_pcie *pcie;
	bool bound, host_suspended, snapshot;
	int owner, phase, dart;
	u64 generation;
};
static struct apple_radio_sleep *apple_radio_active;
static int apple_radio_snapshot(struct apple_radio_sleep *s, bool held)
{
	assert(s->pcie->radio_closed && s->snapshot == held);
	return 0;
}
static bool pci_wait_for_pending_transaction(struct pci_dev *dev)
{
	return !dev->busy;
}
static int apple_dart_sleep_seal(int *dart)
{
	++*dart;
	return 0;
}
/* ENDPOINTS */
static void check_receipts(void)
{
	struct pci_dev wifi = { .command = 7 }, bt = { .command = 7 }, other = {0};
	struct apple_pcie host = {0};
	struct apple_radio_sleep s = {
		.fn = { { .pdev = &wifi }, { .pdev = &bt } }, .pcie = &host,
		.bound = true, .owner = current, .host_suspended = true, .generation = 9,
	};

	/* J516C has no managed owner. Success publishes no stop receipt. */
	assert(!apple_radio_sleep_owned(&wifi.dev) && !apple_radio_sleep_owned(&bt.dev));
	assert(!apple_radio_sleep_endpoint_suspended(&wifi.dev));
	assert(!apple_radio_sleep_endpoint_suspended(&bt.dev));
	assert(apple_radio_seal(&s, 9) == -ESTALE);
	assert(!s.fn[0].suspended && !s.fn[1].suspended);

	apple_radio_active = &s;
	for (int i = 0; i < 2; ++i) {
		struct device *dev = &s.fn[i].pdev->dev;
		assert(apple_radio_sleep_owned(dev));
		assert(!apple_radio_sleep_endpoint_suspended(dev));
		assert(apple_radio_sleep_endpoint_suspended(dev) == -ESTALE);
		assert(!apple_radio_sleep_endpoint_suspended(&other.dev));
		assert(apple_radio_seal(&s, 9) == -EBUSY);
		s.fn[1 - i].suspended = 8;
		assert(apple_radio_seal(&s, 9) == -EBUSY);
		assert(!s.snapshot && !host.radio_closed && !s.dart);
		assert(!wifi.write_count && !bt.write_count);
		s.fn[0].suspended = s.fn[1].suspended = 0;
	}
	assert(!apple_radio_sleep_endpoint_suspended(&wifi.dev));
	assert(!apple_radio_sleep_endpoint_suspended(&bt.dev));
	assert(apple_radio_seal(&s, 8) == -ESTALE);
	assert(!apple_radio_seal(&s, 9));
	assert(s.phase == APPLE_RADIO_SEALED && s.dart == 1);
	assert(wifi.command == 3 && bt.command == 3);
	assert(apple_radio_seal(&s, 9) == -EPERM && s.dart == 1);
	assert(!apple_radio_bme_restore(&s.fn[1]) && !apple_radio_bme_restore(&s.fn[0]));

	/* Even two current receipts cannot fence an outstanding transaction. */
	s.phase = APPLE_RADIO_OPEN;
	s.snapshot = host.radio_closed = false;
	bt.busy = true;
	assert(apple_radio_seal(&s, 9) == -EBUSY && s.dart == 1);
	assert(!apple_radio_bme_restore(&s.fn[1]) && !apple_radio_bme_restore(&s.fn[0]));
	assert(wifi.command == 7 && bt.command == 7);
	apple_radio_active = NULL;
	puts("PASS: unowned peers, stale/duplicate receipts and outstanding DMA");
}
'''


def add_receipts(fixture):
    dt = root / 'arch/arm64/boot/dts/apple'
    assert '#include "t603x-j514-j516.dtsi"' in (dt / 't6031-j516c.dts').read_text()
    shared = (dt / 't603x-j514-j516.dtsi').read_text().split('&port00 {', 1)[1].split('\n};', 1)[0]
    assert 'wifi@0,0' in shared and 'bluetooth@0,1' in shared
    gp = (dt / 't6031-die0.dtsi').read_text().split('pcie0: pcie@', 1)[1].split(';', 1)[0]
    assert '"apple,t6031-pcie", "apple,t6020-pcie"' in gp
    register = source.split('static void apple_radio_register(', 1)[1].split('\n}', 1)[0]
    assert 'if (!of_device_is_compatible(pcie->dev->of_node, "apple,t8132-pcie") ||' in register
    endpoint = source[source.index('static struct apple_radio_function *apple_radio_endpoint('):
                      source.index('EXPORT_SYMBOL_GPL(apple_radio_sleep_owned)')]
    bodies = [endpoint] + [function(n) for n in ('apple_radio_sleep_endpoint_suspended',
                                                'apple_radio_valid', 'apple_radio_commands_held',
                                                'apple_radio_seal')]
    fixture = fixture.replace('struct pci_dev {', 'struct device { int id; };\n'
                              'struct pci_dev { struct device dev; bool busy;')
    fixture = fixture.replace('struct apple_radio_function {',
                              'struct apple_radio_function { uint64_t suspended;')
    checks = RECEIPTS.replace('/* ENDPOINTS */', '\n'.join(bodies))
    return fixture.replace('int main(void)\n{', checks + '\nint main(void)\n{\n\tcheck_receipts();')


actual = "\n".join(
    function(n) for n in ("apple_radio_bme_hold", "apple_radio_bme_restore")
)
fixture = (
    Path(__file__)
    .with_suffix(".c")
    .read_text()
    .replace("/* ACTUAL_FUNCTIONS */", actual)
)
with tempfile.TemporaryDirectory() as t:
    p = Path(t) / "test.c"
    fixture = add_receipts(fixture)
    assert "check_receipts();" in fixture
    b = Path(t) / "test"
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    mutations = {
        "skip-peer": ("smp_load_acquire(&s->fn[i].suspended) != generation", "false"),
        "stale-peer": ("smp_load_acquire(&s->fn[i].suspended) != generation",
                       "!smp_load_acquire(&s->fn[i].suspended)"),
        "skip-drain": ("if (!pci_wait_for_pending_transaction(s->fn[i].pdev))",
                       "if (!pci_wait_for_pending_transaction(s->fn[i].pdev) && false)"),
    }
    variants = {"real": fixture}
    for name, (old, new) in mutations.items():
        assert fixture.count(old) == 1, name
        variants[name] = fixture.replace(old, new)
    for name, unit in variants.items():
        p.write_text(unit)
        subprocess.run(
            ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(p), "-o", str(b)],
            check=True,
        )
        run = subprocess.run([str(b)], capture_output=True, text=True)
        assert run.returncode == (0 if name == "real" else -signal.SIGABRT), (name, run.stderr)
        if name == "real":
            print(run.stdout, end="")
    print(f"PASS {len(mutations)} endpoint receipt negative controls")
