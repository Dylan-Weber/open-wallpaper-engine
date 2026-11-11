// Host shim for the throwaway engine spike. Evaluated after bootstrap.js. The native side provides __enumLayers() and
// the engine.frametime/runtime getters; everything else a More Physics script touches is stubbed here.
Object.defineProperty(globalThis.engine, 'screenResolution', { get() { return new Vec2(1920, 1080); } });
globalThis.engine.registerAsset = (path) => path;
globalThis.__scripts = [];
globalThis.__initAll = () => { for (const s of __scripts) s.init(); };
globalThis.__updateAll = () => { for (const s of __scripts) s.update(); };
const __softLayers = [];
function __makeSoftLayer(cfg) {   // a layer created by the script (cloth mesh): plain properties, like an unbound node
    const l = { name: cfg.name, origin: new Vec3(0, 0, 0), angles: new Vec3(0, 0, 0), scale: new Vec3(1, 1, 1),
                getChildren() { return []; }, destroy() { this.dead = true; } };
    __softLayers.push(l);
    return l;
}
const __scene = {
    enumerateLayers() { const a = __enumLayers(); a.includes = (x) => a.indexOf(x) >= 0; return a; },
    getCameraTransforms() { return { eye: new Vec3(0, 6, 18), center: new Vec3(0, 4, 0), up: new Vec3(0, 1, 0) }; },
    fov: 60, clicked: false, __applies: 0,
    createModelData(o) { return { __model: true, applyData(p) { __scene.__applies++; } }; },
    createLayer(cfg) { const s = cfg.scale; return __createLayer(cfg.name || '', s ? s.x : 1, s ? s.y : 1, s ? s.z : 1); },
    destroyLayer(l) { if (l) __destroyLayer(l); },
    getLayer(name) { for (const l of __enumLayers()) if (l.name === name) return l; return null; },
    getInitialLayerConfig(l) { return { name: l.name, scale: l.scale, origin: l.origin, angles: l.angles, model: 'models/checkered_sphere/checkered_sphere.mdl' }; },
};
__wwBindScene(__scene);
globalThis.__summary = function () {
    const w = __scene.cannon_world;
    if (!w) return 'no world';
    let sy = 0, my = 0, asleep = 0, n = 0;
    for (const b of w.bodies) { n++; sy += b.position.y; my = Math.max(my, b.position.y); if (b.sleepState === 2) asleep++; }
    const ls = __enumLayers(); let ly = 0; for (const l of ls) ly += l.origin.y;
    return 'bodies ' + n + ' meany ' + (sy / n).toFixed(3) + ' maxy ' + my.toFixed(3) + ' asleep ' + asleep +
        ' contacts ' + w.contacts.length + ' stepnumber ' + shared.cannon_stepnumber + ' layersMeanY ' + (ly / ls.length).toFixed(3) +
        ' sceneLayers ' + ls.length + ' meshUploads ' + __scene.__applies;
};
