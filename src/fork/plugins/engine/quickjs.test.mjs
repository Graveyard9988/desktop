import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";

test("QuickJS drains asynchronous inuGram callbacks in a persistent context", async () => {
	const dist = new URL("../../../../worktree/Telegram/ThirdParty/widget-sandbox/packages/quickjs-wasm/dist/", import.meta.url);
	const { default: create } = await import(new URL("emscripten-module.mjs", dist));
	const { QuickJSFFI } = await import(new URL("ffi.mjs", dist));
	const module = await create({ wasmBinary: readFileSync(new URL("emscripten-module.wasm", dist)) });
	const api = new QuickJSFFI(module);
	const runtime = api.QTS_NewRuntime();
	api.QTS_RuntimeSetMemoryLimit(runtime, 32 * 1024 * 1024);
	const ctx = api.QTS_NewContext(runtime, 0);
	const job = module._malloc(4);
	const free = ptr => api.QTS_FreeValuePointer(ctx, ptr);
	function evaluate(code) {
		const length = module.lengthBytesUTF8(code);
		const ptr = module._malloc(length + 1);
		module.stringToUTF8(code, ptr, length + 1);
		const result = api.QTS_Eval(ctx, ptr, length, "inugram.js", 0, 0);
		module._free(ptr);
		assert.ok(result && !api.QTS_ResolveException(ctx, result));
		return result;
	}
	let seq = 0;
	function event(request) {
		const line = JSON.stringify({ api: 1, seq: ++seq, ...request });
		const promise = evaluate("dispatch(" + JSON.stringify(line) + ")");
		free(api.QTS_ExecutePendingJob(runtime, 100, job));
		const result = api.QTS_PromiseResult(ctx, promise);
		const ptr = api.QTS_GetString(ctx, result);
		const text = module.UTF8ToString(ptr);
		api.QTS_FreeCString(ctx, ptr);
		assert.equal(api.QTS_PromiseState(ctx, promise), 1, text);
		free(result);
		free(promise);
		return JSON.parse(text);
	}
	try {
		free(evaluate("const dispatch = " + readFileSync(new URL("inugram.js", import.meta.url), "utf8")));
		const result = event({
			op: "load", state: {}, grants: { command: true }, slot: 1,
			source: `
				let count = 0;
				inu.interceptSendMessage({ text: /^\\./ }, async ({message}) => {
					await Promise.resolve();
					message.text = message.text.text.slice(1) + ++count;
					return "send";
				});
				inu.onUnload(() => localStorage.setItem("counter", count));
			`,
		});
		assert.equal(result.command, true);
		assert.equal(event({ op: "command", text: ".абв" }).text, "абв1");
		assert.equal(event({ op: "command", text: ".hello" }).text, "hello2");
		assert.equal(event({ op: "unload" }).state.counter, "2");
	} finally {
		module._free(job);
		api.QTS_FreeContext(ctx);
		api.QTS_FreeRuntime(runtime);
	}
});
