(() => {
	"use strict";
	const actions = new Map(), listeners = new Set(), edits = new Set(), sends = new Set(), cleanup = new Set();
	let account, grants, envInfo, page, rows = [], toast = "", revision = 0;
	const store = new Map();
	const text = value => String(value?.text ?? value ?? "");
	const dispose = fn => {
		let active = true;
		const off = () => {
			if (active) fn();
			active = false;
		};
		if (Symbol.dispose) off[Symbol.dispose] = off;
		return off;
	};
	function register(set, fn) {
		set.add(fn);
		return dispose(() => set.delete(fn));
	}
	function action(place, options) {
		if (!options.id || !options.callback) throw Error("action");
		const key = place + ":" + options.id;
		const entry = { place, options };
		actions.set(key, entry);
		return dispose(() => {
			if (actions.get(key) === entry) actions.delete(key);
		});
	}
	const localStorage = {
		get length() { return store.size; },
		key: i => [...store.keys()][i] ?? null,
		getItem: k => store.get(String(k)) ?? null,
		setItem(k, v) { store.set(String(k), String(v)); },
		removeItem(k) { store.delete(String(k)); },
		clear() { store.clear(); }
	};
	class PluginError extends Error {
		constructor(code, message) {
			super(message || code);
			this.name = "PluginError";
			this.code = code;
		}
	}
	class RpcError extends Error {
		constructor(code, message) {
			super(message || String(code));
			this.name = "RpcError";
			this.code = code;
			this.text = message || "";
		}
	}
	class Message {
		constructor(raw) {
			this.raw = raw;
			this.id = raw.id;
			this.date = raw.date;
			this.editDate = raw.editDate || null;
			this.out = raw.out;
			this.dialogId = raw.dialogId;
			this.senderId = raw.senderId;
			this.topicId = raw.topicId || null;
			this.replyToMessageId = raw.replyToMessageId || null;
			this.text = raw.message;
			this.textWithEntities = { text: this.text, entities: [] };
			this.isService = false;
			Object.freeze(this);
		}
		toJSON() { return this.raw; }
	}
	const ui = {
		toast(value) { toast = text(value); },
		async bulletin(o) { toast = text(o.text ?? o.title); return "dismissed"; },
		header: label => ({ kind: "label", text: label }),
		separator: label => ({ kind: "label", text: label }),
		check: o => ({ ...o, kind: "check" }),
		select: o => ({ ...o, kind: "select" }),
		input: o => ({ ...o, kind: "input" }),
		button: o => ({ ...o, kind: "button" }),
		settingsPage: o => ({
			...o, invalidate() { ++revision; },
			dispose() { if (page === this) page = null; }
		})
	};
	const inu = {
		ui, Message, PluginError, RpcError,
		info: () => envInfo,
		toSimpleDialogId: id => id < -1000000000000 ? id + 1000000000000 : id,
		toMarkedDialogId: (id, type) => type === "channel" ? -1000000000000 - Math.abs(id) : type === "chat" ? -Math.abs(id) : Math.abs(id),
		icons: { common: name => name },
		account(id) { return id == null || account.id === id ? account : undefined; },
		accounts: () => [account],
		withCurrentAccount(fn) {
			const off = fn(account);
			if (typeof off !== "function") return dispose(() => {});
			const remove = register(cleanup, off);
			return dispose(() => { remove(); off(); });
		},
		onUnload: fn => register(cleanup, fn),
		registerSettings(value) {
			page = value;
			return dispose(() => { if (page === value) page = null; });
		},
		registerGlobalAction: o => action("global", o),
		registerChatAction: o => action("chat", o),
		registerProfileAction: o => action("profile", o),
		registerMessageAction: o => action("message", o),
		onNewMessage(fn) {
			if (!grants.read) throw Error("onUpdate(new_message)");
			return register(listeners, fn);
		},
		onMessageEdited(fn) {
			if (!grants.read) throw Error("onUpdate(edit_message)");
			return register(edits, fn);
		},
		interceptSendMessage(filter, handler) {
			if (!grants.command) throw Error("interceptSendMessage");
			if (!handler) [filter, handler] = [{}, filter];
			if (filter.stage && filter.stage !== "compose") throw Error("stage");
			return register(sends, { filter, handler });
		}
	};
	function matches(filter, message, peerType) {
		const f = filter.text;
		if (f instanceof RegExp) {
			f.lastIndex = 0;
			if (!f.test(message.text.text)) return false;
		} else if (f != null && f !== true) return false;
		if (filter.peer != null && ![filter.peer].flat().some(p =>
			p === peerType || p === message.peer)) return false;
		return !filter.media && !filter.forward;
	}
	function context(req) {
		const ctx = { account, dialogId: req.dialogId, topicId: req.topicId || undefined };
		if (req.message) {
			ctx.source = "bubble";
			ctx.messages = [new Message(req.message)];
		}
		return ctx;
	}
	async function dispatch(req) {
		switch (req.op) {
		case "load": {
			account = Object.freeze({
				id: req.slot,
				userId: req.userId || 0,
				isCurrent: () => true,
				previewMessage: m => m.text
			});
			const lang = String(req.language || "").toLowerCase();
			envInfo = Object.freeze({
				platform: "desktop",
				appVersion: String(req.appVersion || ""),
				appBuild: "",
				apiVersion: 1,
				layer: req.layer || 0,
				language: lang,
				languages: Object.freeze(lang ? [lang] : []),
				header: Object.freeze(req.header || {})
			});
			grants = req.grants;
			for (const [k, v] of Object.entries(req.state)) localStorage.setItem(k, v);
			const ignore = () => {};
			globalThis.console = { log: ignore, info: ignore, warn: ignore, debug: ignore, error: ignore };
			if (req.preview) {
				const preview = (0, eval)(req.source + "\n;preview");
				if (typeof preview !== "function") throw Error("preview");
				action("message", {
					id: "preview", text: "text.preview",
					callback: async ctx => ui.toast(await preview(ctx.messages[0].text))
				});
			} else {
				Object.assign(globalThis, { inu, localStorage: new Proxy(localStorage, {
					get(target, key) {
						return key in target ? target[key] : store.get(String(key));
					},
					set(target, key, value) {
						target.setItem(key, value);
						return true;
					},
					deleteProperty(target, key) {
						target.removeItem(key);
						return true;
					}
				}) });
				(0, eval)(req.source);
			}
			await Promise.resolve();
			return {};
		}
		case "message":
			for (const fn of listeners) await fn(new Message(req.message), account);
			return {};
		case "edit":
			for (const fn of edits) await fn(new Message(req.message), account);
			return {};
		case "command": {
			let value = req.text;
			for (const { filter, handler } of sends) {
				const message = { peer: req.dialogId, text: { text: value, entities: [] }, media: [] };
				if (!matches(filter, message, req.peerType)) continue;
				const ctx = { account, message };
				const verdict = await handler(ctx);
				if (verdict === "drop") return { drop: true };
				if (verdict !== "send" || ctx.message.peer !== req.dialogId
					|| ctx.message.media?.length || ctx.message.forward) throw Error("verdict");
				value = text(ctx.message.text);
			}
			return { text: value };
		}
		case "menu": {
			const ctx = context(req), items = [];
			for (const [key, { place, options: o }] of actions) {
				if (place !== req.place || (o.placements && !o.placements.includes("bubble"))) continue;
				if (o.visible && !await o.visible(ctx)) continue;
				const label = typeof o.text === "function" ? await o.text(ctx) : o.text;
				items.push({ key, text: text(label) });
				if (items.length >= 8) break;
			}
			return { items };
		}
		case "click": {
			const entry = actions.get(req.key);
			if (entry?.place === req.place) await entry.options.callback(context(req));
			return {};
		}
		case "settings":
			rows = (await page.items()).filter(Boolean).slice(0, 40);
			return { revision: ++revision, items: rows.map(o => ({
				kind: o.kind, text: text(o.text), value: o.checked ?? o.selected ?? o.value,
				items: o.items?.map(text)
			})) };
		case "change": {
			if (req.revision !== revision) return {};
			const row = rows[req.index];
			if (row.kind === "button") await row.onClick();
			else await row.onChange(req.value);
			return {};
		}
		case "unload":
			for (const fn of cleanup) await fn();
			return { exit: true };
		default: throw Error("event");
		}
	}
	return async input => {
		const req = JSON.parse(input);
		if (req.api !== 1) throw Error("api");
		toast = "";
		const result = await dispatch(req);
		return JSON.stringify({
			...result, api: 1, seq: req.seq, toast, settings: !!page,
			places: [...new Set([...actions.values()].map(a => a.place))],
			read: !!(listeners.size || edits.size), command: !!sends.size, state: Object.fromEntries(store)
		});
	};
})()
