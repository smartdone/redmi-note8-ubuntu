// Long press (touch) or right click on an empty part of the Ubuntu Dock opens
// a menu to put the dock on the left, right or bottom edge. Long press on an
// app icon still opens that app's own menu (the icons handle their events).
//
// The dock is found by actor name: each DashToDock ("dashtodockContainer") is
// added to Main.layoutManager.uiGroup, and Ubuntu Dock recreates it whenever
// dock-position changes, so new ones are picked up through child-added.
// Clutter.ClickAction (GNOME 46) does the press/long-press handling.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const DOCK_SCHEMA = 'org.gnome.shell.extensions.dash-to-dock';
const POSITIONS = [
    ['LEFT', 'Left', St.Side.LEFT],
    ['RIGHT', 'Right', St.Side.RIGHT],
    ['BOTTOM', 'Bottom', St.Side.BOTTOM],
];

export default class DockPositionExtension extends Extension {
    enable() {
        // The dock's schema is installed with ubuntu-dock (or dash-to-dock).
        const source = Gio.SettingsSchemaSource.get_default();
        if (!source.lookup(DOCK_SCHEMA, true))
            return;
        this._settings = new Gio.Settings({schema_id: DOCK_SCHEMA});
        this._actions = new Map();   // dock actor -> [target, action]

        const group = Main.layoutManager.uiGroup;
        group.get_children().forEach(a => this._attach(a));
        this._childAddedId = group.connect('child-added', (_g, a) => this._attach(a));
    }

    disable() {
        if (this._childAddedId) {
            Main.layoutManager.uiGroup.disconnect(this._childAddedId);
            this._childAddedId = 0;
        }
        this._closeMenu();
        for (const [dock, [target, action, destroyId]] of this._actions) {
            dock.disconnect(destroyId);
            target.remove_action(action);
        }
        this._actions = null;
        this._settings = null;
    }

    _attach(dock) {
        if (dock.name !== 'dashtodockContainer' || this._actions.has(dock))
            return;
        // _box is the dock's reactive background; the container itself is not.
        const target = dock._box ?? dock;
        target.reactive = true;
        const action = new Clutter.ClickAction();
        action.connect('long-press', (a, _actor, state) => {
            if (state === Clutter.LongPressState.ACTIVATE)
                this._openMenu(...a.get_coords());
            return true;
        });
        action.connect('clicked', a => {
            if (a.get_button() === Clutter.BUTTON_SECONDARY)
                this._openMenu(...a.get_coords());
        });
        target.add_action(action);
        const destroyId = dock.connect('destroy', () => this._actions?.delete(dock));
        this._actions.set(dock, [target, action, destroyId]);
    }

    _openMenu(x, y) {
        this._closeMenu();
        const current = this._settings.get_string('dock-position');
        const side = POSITIONS.find(p => p[0] === current)?.[2] ?? St.Side.BOTTOM;

        // 1x1 anchor at the touch point, so the menu opens next to the finger
        // and not in the middle of a screen-wide dock.
        const anchor = new St.Widget({x, y, width: 1, height: 1});
        Main.uiGroup.add_child(anchor);
        const menu = new PopupMenu.PopupMenu(anchor, 0.5, side);
        menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem('Dock position'));
        for (const [value, label] of POSITIONS) {
            const item = menu.addAction(label, () => {
                this._settings.set_string('dock-position', value);
            });
            item.setOrnament(value === current
                ? PopupMenu.Ornament.CHECK : PopupMenu.Ornament.NO_DOT);
        }
        Main.uiGroup.add_child(menu.actor);
        const manager = new PopupMenu.PopupMenuManager(anchor);
        manager.addMenu(menu);
        menu.connect('open-state-changed', (_m, open) => {
            if (!open)
                // after the item's callback has run
                setTimeout(() => this._closeMenu(menu), 0);
        });
        this._menu = {menu, anchor, manager};
        menu.open(true);
    }

    _closeMenu(onlyMenu) {
        if (!this._menu || (onlyMenu && this._menu.menu !== onlyMenu))
            return;
        const {menu, anchor} = this._menu;
        this._menu = null;
        menu.destroy();
        anchor.destroy();
    }
}
