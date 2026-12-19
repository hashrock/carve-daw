// Feature: reset-sound (features/reset-sound.md).
// Precondition: a song with notes is open (run open-sample-song first).
// Proof: the logo menu has the item; chosen while the song plays, the bar
// counter goes on and the song is no more unsaved than before. The message
// ("発音をリセットしました") is only in the screenshot, not in the tree.
const main = await cua.getApp({pid: PID, windowId: MAIN});
const find = async (text) => {
  const s = await main.getState({query: text, include_screenshot: false});
  const row = s.tree_markdown.split("\n").find(l => l.includes(text) && /\[\d+\]/.test(l));
  return row ? s.snapshot_id + ":" + row.match(/\[(\d+)\]/)[1] : null;
};
const bar = async () => Number((await main.getState({query: "AXTextArea", include_screenshot: false})).tree_markdown.match(/AXTextArea = "(\d+)"/)[1]);
const title = async () => (await cua.call("list_windows", {pid: PID})).windows.find(w => w.window_id === MAIN).title;
const shot = (id, name) => cua.call("get_window_state", {pid: PID, window_id: id, query: "Carve", screenshot_out_file: OUT + "/" + name});

await main.click(await find("停止して先頭に戻る"));
await cua.sleep(300);
const titleBefore = await title();
await main.click(await find("再生 / 一時停止"));
await cua.sleep(1500);
const barAtReset = await bar();   // not readable while the menu is open
const logo = await find("開く、保存、書き出し");
if (!logo) return {pass: false, why: "no logo button", tree: (await main.getState({include_screenshot: false})).tree_markdown.slice(0, 3000)};
await main.click(logo);
await cua.sleep(700);
const menu = (await cua.call("list_windows", {pid: PID})).windows.find(w => w.title === "menu");
if (!menu) return {pass: false, why: "no menu window"};
await shot(menu.window_id, "reset-sound-menu.png");
const items = await cua.getApp({pid: PID, windowId: menu.window_id});
const item = (await items.query({role: "AXMenuItem"})).find(e => (e.label || "").includes("発音をリセット"));
if (!item) return {pass: false, why: "no Reset Sound item"};
await items.click(item.element_token);
await cua.sleep(600);
await shot(MAIN, "reset-sound-after.png");
await cua.sleep(2500);
const barAfter = await bar();
const titleAfter = await title();
await main.click(await find("停止して先頭に戻る"));
return {pass: barAfter > barAtReset && titleAfter === titleBefore, barAtReset, barAfter, titleBefore, titleAfter, screenshots: [OUT + "/reset-sound-menu.png", OUT + "/reset-sound-after.png"]};
