import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { spawnSync } from "node:child_process";
import { runInNewContext } from "node:vm";

const source = readFileSync(new URL("inugram.js", import.meta.url), "utf8");
const message = { id: 12, message: "привіт", dialogId: 10, senderId: 3, date: 100, out: false };
const base = { api: 1, slot: 2, id: "test", state: {}, grants: { read: true, command: true } };
const load = (source, extra = {}) => ({ ...base, op: "load", source, ...extra });
function runtime() {
	const dispatch = runInNewContext(source);
	let seq = 0;
	return async event => JSON.parse(await dispatch(JSON.stringify({ api: 1, seq: ++seq, ...event })));
}

test("inuGram session, settings, actions, command filters, message events and cleanup", async () => {
	const send = runtime();
	const result = await send(load(`
		inu.registerSettings(inu.ui.settingsPage({ items: () => [
			inu.ui.check({ text: "On", checked: false, onChange: v => localStorage.setItem("on", v) }),
			inu.ui.select({ text: "Mode", selected: 1, items: ["first", "second"], onChange: () => {} })
		] }));
		inu.registerMessageAction({ id: "count", text: async ctx => ctx.messages[0].text,
			callback: ctx => inu.ui.toast(ctx.messages[0].senderId) });
		inu.onNewMessage((m, a) => localStorage.setItem("seen", a.id + ":" + m.text));
		inu.interceptSendMessage({ text: /^!/ }, async ({message}) => {
			if (message.text.text === "!stop") return "drop";
			message.text = message.text.text.slice(1);
			return "send";
		});
		inu.onUnload(() => inu.ui.toast("bye"));
	`));
	assert.equal(result.command && result.settings && result.read, true);
	assert.deepEqual(result.places, ["message"]);
	const page = await send({ op: "settings" });
	assert.deepEqual(page.items[1].items, ["first", "second"]);
	assert.equal((await send({ op: "change", revision: page.revision, index: 0, value: true })).state.on, "true");
	assert.equal((await send({ op: "message", message })).state.seen, "2:привіт");
	const ctx = { place: "message", message };
	const menu = await send({ op: "menu", ...ctx });
	assert.equal(menu.items[0].text, "привіт");
	assert.equal((await send({ op: "click", ...ctx, key: menu.items[0].key })).toast, "3");
	assert.equal((await send({ op: "command", text: "!ok" })).text, "ok");
	assert.equal((await send({ op: "command", text: "/unrelated" })).text, "/unrelated");
	assert.equal((await send({ op: "command", text: "!stop" })).drop, true);
	assert.equal((await send({ op: "unload" })).toast, "bye");
});

test("missing grants and protocol mismatch fail, legacy preview is user invoked", async () => {
	await assert.rejects(runtime()(load("inu.onNewMessage(() => {})", { grants: {} })));
	await assert.rejects(runtime()(load("inu.interceptSendMessage(() => 'drop')", { grants: {} })));
	await assert.rejects(runtime()(load("", { api: 2 })));
	const send = runtime();
	const started = await send(load("function preview(t) { return t.toUpperCase(); }", { preview: true, grants: {} }));
	assert.equal(started.read || started.command, false);
	assert.equal((await send({ op: "click", key: "message:preview", place: "message", message })).toast, "ПРИВІТ");
});

test("inuGram restores state and ignores changes from a stale settings page", async () => {
	const send = runtime();
	await send(load(`
		inu.registerSettings(inu.ui.settingsPage({ items: () => [
			inu.ui.check({ text: "On", checked: localStorage.on === "true", onChange: v => localStorage.on = v })
		] }));
	`, { state: { on: "true" } }));
	const first = await send({ op: "settings" });
	assert.equal(first.items[0].value, true);
	const second = await send({ op: "settings" });
	const change = { op: "change", index: 0, value: false };
	assert.equal((await send({ ...change, revision: first.revision })).state.on, "true");
	assert.equal((await send({ ...change, revision: second.revision })).state.on, "false");
});

function python(events) {
	const adapter = readFileSync(new URL("exteragram.py", import.meta.url), "utf8");
	return spawnSync("python", ["-I", "-B", "-S", "-Xutf8", "-c", adapter], {
		input: events.map((event, seq) => JSON.stringify({ api: 1, seq, ...event })).join("\n") + "\n",
		encoding: "utf8", timeout: 5000,
	});
}

test("exteraGram BasePlugin settings, text hooks and menu callbacks", () => {
	const result = python([load(`
__id__ = "test"
__name__ = "test"
from base_plugin import BasePlugin, MenuItemType, MenuItemData, HookResult, HookStrategy
from ui.settings import Switch, Input
from ui.bulletin import BulletinHelper
class Test(BasePlugin):
    def on_plugin_load(self):
        self.add_hook("TL_updateNewMessage")
        self.add_on_send_message_hook()
        self.add_menu_item(MenuItemData(MenuItemType.MESSAGE_CONTEXT_MENU, "test",
            lambda ctx: BulletinHelper.show_info(ctx["message"].messageText), item_id="test"))
    def create_settings(self):
        return [Switch("active", "Test", False), Input("value", "Value", "abc")]
    def on_update_hook(self, name, account, update):
        self.set_setting("seen", update.message.message)
    def on_send_message_hook(self, account, params):
        if params.message == ".stop":
            return HookResult(HookStrategy.CANCEL)
        params.message = params.message[1:]
        return HookResult(HookStrategy.MODIFY, params=params)
    def on_plugin_unload(self):
        self.set_setting("done", True)
`), { op: "settings" }, { op: "change", revision: 1, index: 0, value: true },
		{ op: "message", message }, { op: "menu", place: "message" },
		{ op: "click", place: "message", key: "test", message },
		{ op: "command", text: ".ok", dialogId: 10 }, { op: "command", text: ".stop", dialogId: 10 },
		{ op: "unload" }]);
	assert.equal(result.status, 0, result.stderr);
	const out = result.stdout.trim().split("\n").map(line => JSON.parse(line));
	assert.equal(out[0].read && out[0].command && out[0].settings, true);
	assert.equal(out[1].items[1].value, "abc");
	assert.equal(out[2].state.active, true);
	assert.equal(out[3].state.seen, "привіт");
	assert.equal(out[4].items[0].key, "test");
	assert.equal(out[5].toast, "привіт");
	assert.equal(out[6].text, "ok");
	assert.equal(out[7].drop, true);
	assert.equal(out[8].state.done, true);
});

test("exteraGram rejects imports outside the adapter and unsupported hooks", () => {
	for (const code of ["import java", "import socket", "from hook_utils import find_class"]) {
		assert.match(python([load(code)]).stderr, /ImportError/);
	}
	const invalid = python([load(`
__id__ = "test"
from base_plugin import BasePlugin
class Test(BasePlugin):
    def on_plugin_load(self):
        self.add_hook("TL_messages_getHistory")
`)]);
	assert.match(invalid.stderr, /ValueError: hook/);
});

test("desktop scan patterns flag Android and unsupported APIs before execution", () => {
	const cpp = readFileSync(new URL("../entiny_plugins.cpp", import.meta.url), "utf8");
	const patterns = Array.from(cpp.matchAll(/unsupported\(uR"rx\((.*)\)rx"_q\)/g), m =>
		new RegExp(m[1].replace(/^\(\?m\)/, ""), "m"));
	assert.ok(patterns.length >= 8);
	for (const sample of ["inu.jvm.findClass()", "inu.xposed.hook()", "import java", "from org.telegram import ui",
		"from hook_utils import find_class", "self.add_hook('TL_messages_getHistory')", "inu.interceptRpc()"]) {
		assert.ok(patterns.some(pattern => pattern.test(sample)), sample);
	}
	for (const sample of ["from base_plugin import BasePlugin", "from ui.settings import Switch",
		"self.add_hook('TL_updateNewMessage')", "self.add_hook('TL_updateEditMessage')",
		"inu.registerMessageAction({})", "inu.info()", "inu.toSimpleDialogId(-1000000000123)",
		"inu.ui.input({})"]) {
		assert.ok(!patterns.some(pattern => pattern.test(sample)), sample);
	}
});

test("inuGram info, input settings, dialog helpers and edit events", async () => {
	const send = runtime();
	const result = await send(load(`
		const info = inu.info();
		localStorage.setItem("env", info.platform + ":" + info.appVersion + ":" + inu.account().userId);
		localStorage.setItem("simple", String(inu.toSimpleDialogId(-1000000000123)));
		inu.registerSettings(inu.ui.settingsPage({ items: () => [
			inu.ui.input({ text: "Prefix", value: "!", onChange: v => localStorage.setItem("prefix", v) })
		] }));
		inu.onMessageEdited((m, a) => localStorage.setItem("edited", m.text + ":" + m.editDate));
	`, { userId: 42, appVersion: "7.6", layer: 234, language: "uk", header: { name: ["Test"] } }));
	assert.equal(result.state.env, "desktop:7.6:42");
	assert.equal(result.state.simple, "-123");
	assert.equal(result.read, true);
	const page = await send({ op: "settings" });
	assert.equal(page.items[0].kind, "input");
	assert.equal((await send({ op: "change", revision: page.revision, index: 0, value: "?" })).state.prefix, "?");
	const edited = await send({ op: "edit", message: { ...message, message: "змінено", editDate: 200 } });
	assert.equal(edited.state.edited, "змінено:200");
});

test("exteraGram metadata attributes and edit update hook", () => {
	const result = python([load(`
__id__ = "edit_test"
__name__ = "Edit Test"
__version__ = "1.2.3"
from base_plugin import BasePlugin
class EditTest(BasePlugin):
    def on_plugin_load(self):
        self.add_hook("TL_updateEditMessage")
        self.set_setting("meta", f"{self.name}:{self.version}")
    def on_update_hook(self, name, account, update):
        self.set_setting("edited", f"{name}:{update.message.message}")
`, { id: "edit_test" }), { op: "edit", message: { ...message, message: "updated", editDate: 201 } }, { op: "unload" }]);
	assert.equal(result.status, 0, result.stderr);
	const out = result.stdout.trim().split("\n").map(line => JSON.parse(line));
	assert.equal(out[0].state.meta, "Edit Test:1.2.3");
	assert.equal(out[1].state.edited, "TL_updateEditMessage:updated");
});
