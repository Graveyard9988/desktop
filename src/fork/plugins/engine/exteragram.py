import builtins
import collections
import dataclasses
import datetime
import enum
import functools
import itertools
import json
import math
import re
import string
import sys
import types
import typing
import __future__


class HookStrategy:
    DEFAULT = NONE = "DEFAULT"
    CANCEL = "CANCEL"
    MODIFY = "MODIFY"
    MODIFY_FINAL = "MODIFY_FINAL"


class HookResult:
    def __init__(self, strategy=HookStrategy.DEFAULT, request=None, response=None,
                 update=None, updates=None, params=None, result=None, error=None):
        self.strategy = strategy
        self.params = params
        self.update = update
        self.result = result
        self.error = error
        self.request = request
        self.response = response
        self.updates = updates


class MenuItemType(str, enum.Enum):
    MESSAGE_CONTEXT_MENU = CHAT_CONTEXT = "MESSAGE_CONTEXT_MENU"
    DRAWER_MENU = "DRAWER_MENU"
    MAIN_MENU = "MAIN_MENU"
    CHAT_ACTION_MENU = "CHAT_ACTION_MENU"
    PROFILE_ACTION_MENU = "PROFILE_ACTION_MENU"

    def __str__(self):
        return self.value


@dataclasses.dataclass
class MenuItemData:
    menu_type: str
    text: str
    on_click: typing.Callable
    item_id: str = None
    icon: str = None
    subtext: str = None
    condition: str = None
    priority: int = 0
    on_long_click: typing.Callable = None


placements = {
    MenuItemType.MESSAGE_CONTEXT_MENU: "message",
    MenuItemType.CHAT_ACTION_MENU: "chat",
    MenuItemType.PROFILE_ACTION_MENU: "profile",
    MenuItemType.DRAWER_MENU: "global",
    MenuItemType.MAIN_MENU: "global",
}
menus = {}
hooks = set()
state = {}
rows = []
revision = 0
toast = ""
slot = 0
plugin = None


class BasePlugin:
    MenuType = MenuItemType
    enabled = True

    @property
    def plugin_id(self):
        return self.id

    def on_plugin_load(self):
        pass

    def on_plugin_unload(self):
        pass

    def create_settings(self):
        return []

    def log(self, message):
        pass

    def get_setting(self, key, default=None):
        return state.get(str(key), default)

    def set_setting(self, key, value, reload_settings=False):
        state[str(key)] = value

    def export_settings(self):
        return dict(state)

    def import_settings(self, settings, reload_settings=True):
        state.update(settings)

    def add_on_send_message_hook(self, priority=0):
        hooks.add("on_send_message_hook")

    def add_hook(self, name, match_substring=False, priority=0):
        if match_substring or name.removeprefix("TL_") not in (
            "updateNewMessage", "updateNewChannelMessage",
            "updateEditMessage", "updateEditChannelMessage",
        ):
            raise ValueError("hook")
        hooks.add(name)

    def remove_hook(self, name):
        hooks.discard(name)

    def add_menu_item(self, menu_item_data, text=None, *, on_click=None, condition=None,
                      priority=0, icon=None, subtext=None, item_id=None):
        item = menu_item_data
        if isinstance(item, str):
            item = MenuItemData(item, text, on_click, item_id, icon, subtext, condition, priority)
        if item.condition or item.menu_type not in placements:
            raise ValueError("menu")
        key = item.item_id or str(id(item))
        menus[key] = item
        return key

    def remove_menu_item(self, item_id):
        return menus.pop(item_id, None) is not None


class BulletinHelper:
    @staticmethod
    def show_info(message, fragment=None):
        global toast
        toast = str(message)

    show_success = show_error = show_info


def run_on_ui_thread(func, delay=0):
    if delay:
        raise ValueError("delay")
    return func()


def setting(kind, fields):
    def create(*args, **kwargs):
        values = dict(zip(fields.split(), args))
        values.update(kwargs)
        if values.get("create_sub_fragment"):
            raise ValueError("subpage")
        return types.SimpleNamespace(kind=kind, **values)
    return create


def module(name, **values):
    result = types.ModuleType(name)
    vars(result).update(values)
    sys.modules[name] = result
    return result


module("base_plugin", BasePlugin=BasePlugin, HookResult=HookResult, HookStrategy=HookStrategy,
       MenuItemData=MenuItemData, MenuItemType=MenuItemType)
module("android_utils", log=lambda data: None, run_on_ui_thread=run_on_ui_thread)
module("client_utils", get_selected_account=lambda: slot, get_hook_account=lambda: slot)
ui = module("ui", __path__=[])
ui.bulletin = module("ui.bulletin", BulletinHelper=BulletinHelper)
ui.settings = module(
    "ui.settings",
    Header=setting("label", "text"),
    Divider=setting("label", "text"),
    Text=setting("button", "text subtext icon accent red on_click"),
    Switch=setting("check", "key text default subtext icon on_change"),
    Selector=setting("select", "key text default items icon on_change"),
    Input=setting("input", "key text default subtext icon on_change"),
    EditText=setting("input", "key hint default multiline max_length mask on_change"),
)

allowed = frozenset(("base_plugin", "android_utils", "client_utils", "ui.settings",
                     "ui.bulletin", "json", "re", "math", "typing", "datetime", "collections",
                     "functools", "string", "itertools", "enum", "dataclasses", "__future__"))


def import_module(name, globals=None, locals=None, fromlist=(), level=0):
    if level or name not in allowed:
        raise ImportError(name)
    return builtins.__import__(name, globals, locals, fromlist, level)


def audit(event, args):
    if event == "open" or event.startswith(("os.", "ctypes.", "socket.", "winreg.", "subprocess.")):
        raise PermissionError(event)


def load(req):
    global plugin, slot
    state.update(req["state"])
    slot = req["slot"]
    scope = {"__name__": req["id"], "__builtins__": dict(vars(builtins), __import__=import_module)}
    for key in ("open", "input", "breakpoint", "exec", "eval", "compile"):
        scope["__builtins__"].pop(key, None)
    scope["__builtins__"]["print"] = lambda *args, **kwargs: None
    exec(compile(req["source"], "<plugin>", "exec"), scope)
    (cls,) = [v for v in scope.values() if isinstance(v, type)
              and v is not BasePlugin and issubclass(v, BasePlugin)]
    if scope["__id__"] != req["id"]:
        raise ValueError("id")
    plugin = cls()
    plugin.id = req["id"]
    plugin.name = str(scope.get("__name__", req["id"]))
    plugin.version = str(scope.get("__version__", ""))
    plugin.description = str(scope.get("__description__", ""))
    plugin.author = str(scope.get("__author__", ""))
    plugin.on_plugin_load()


def describe(row):
    value = state.get(getattr(row, "key", None), getattr(row, "default", None))
    return {"kind": row.kind, "text": getattr(row, "text", None) or getattr(row, "hint", ""),
            "value": value, "items": getattr(row, "items", [])}


def simple_dialog_id(value):
    return value + 10**12 if value is not None and value < -10**12 else value


class Message:
    def __init__(self, raw):
        self.messageOwner = types.SimpleNamespace(**raw)
        self.messageText = raw["message"]

    def getId(self):
        return self.messageOwner.id

    def getDialogId(self):
        return simple_dialog_id(self.messageOwner.dialogId)

    def isOut(self):
        return self.messageOwner.out

    def getSenderId(self):
        return simple_dialog_id(self.messageOwner.senderId)

    def getDate(self):
        return self.messageOwner.date

    def getEditDate(self):
        return getattr(self.messageOwner, "editDate", 0) or 0

    def getReplyToMsgId(self):
        return getattr(self.messageOwner, "replyToMessageId", 0) or 0


def dispatch(req):
    global rows, revision
    op = req["op"]
    if op == "load":
        load(req)
    elif op == "settings":
        rows = (plugin.create_settings() or [])[:40]
        revision += 1
        return {"revision": revision, "items": [describe(row) for row in rows]}
    elif op == "change" and req["revision"] == revision:
        row = rows[req["index"]]
        if row.kind == "button":
            if getattr(row, "on_click", None):
                row.on_click(None)
        else:
            plugin.set_setting(row.key, req["value"])
            if getattr(row, "on_change", None):
                row.on_change(req["value"])
    elif op == "menu":
        items = sorted(menus.items(), key=lambda pair: -pair[1].priority)
        return {"items": [{"key": key, "text": item.text} for key, item in items
                          if placements[item.menu_type] == req["place"]][:8]}
    elif op == "click":
        item = menus.get(req["key"])
        if item and placements[item.menu_type] == req["place"]:
            dialog = simple_dialog_id(req.get("dialogId"))
            context = {"account": slot, "dialog_id": dialog}
            if dialog:
                context["chatId" if dialog < 0 else "userId"] = abs(dialog)
            if "message" in req:
                context["message"] = Message(req["message"])
            item.on_click(context)
    elif op == "message":
        raw = req["message"]
        name = "updateNewChannelMessage" if raw["dialogId"] < -10**12 else "updateNewMessage"
        for hook in (name, "TL_" + name):
            if hook in hooks:
                update = types.SimpleNamespace(message=types.SimpleNamespace(**raw))
                plugin.on_update_hook(hook, slot, update)
    elif op == "edit":
        raw = req["message"]
        name = "updateEditChannelMessage" if raw["dialogId"] < -10**12 else "updateEditMessage"
        for hook in (name, "TL_" + name):
            if hook in hooks:
                update = types.SimpleNamespace(message=types.SimpleNamespace(**raw))
                plugin.on_update_hook(hook, slot, update)
    elif op == "command":
        dialog = simple_dialog_id(req["dialogId"])
        params = types.SimpleNamespace(message=req["text"], peer=dialog)
        verdict = plugin.on_send_message_hook(slot, params)
        if verdict and verdict.strategy == HookStrategy.CANCEL:
            return {"drop": True}
        if verdict and verdict.strategy in (HookStrategy.MODIFY, HookStrategy.MODIFY_FINAL):
            result = verdict.params or params
            if result.peer != dialog or not isinstance(result.message, str):
                raise ValueError("command")
            return {"text": result.message}
        return {"text": req["text"]}
    elif op == "unload":
        plugin.on_plugin_unload()
    return {}


def serve():
    global toast
    sys.addaudithook(audit)
    for line in sys.stdin.buffer:
        req = json.loads(line)
        if req["api"] != 1:
            raise ValueError("api")
        toast = ""
        result = dispatch(req)
        result.update(api=1, seq=req["seq"], toast=toast, state=state,
                      settings=type(plugin).create_settings != BasePlugin.create_settings,
                      places=list(set(placements[item.menu_type] for item in menus.values())),
                      read=bool(hooks - {"on_send_message_hook"}), command="on_send_message_hook" in hooks)
        payload = json.dumps(result, ensure_ascii=False, allow_nan=False).encode("utf-8")
        if len(payload) > 131072:
            raise ValueError("size")
        sys.stdout.buffer.write(payload + b"\n")
        sys.stdout.buffer.flush()
        if req["op"] == "unload":
            return


serve()
