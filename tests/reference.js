// Offline comparison only. Render the source file using the independent official TS/WebGL pipeline.
async args => {
    const s = args.modern ? window.spine42 : window.spine;
    const web = args.modern ? s : s.webgl;
    const canvas = document.createElement("canvas");
    const w = canvas.width = args.w, h = canvas.height = args.h;
    const gl = canvas.getContext("webgl", { alpha: true, antialias: false, preserveDrawingBuffer: true });
    const ctx = new web.ManagedWebGLRenderingContext(gl);
    const pages = new Map();
    for (const [name, encoded] of Object.entries(args.pages)) {
        const raw = Uint8Array.from(atob(encoded), c => c.charCodeAt(0));
        const bitmap = await createImageBitmap(new Blob([raw]), {premultiplyAlpha:"none", colorSpaceConversion:"none"});
        pages.set(name,new web.GLTexture(ctx,bitmap));
    }
    const atlas = new s.TextureAtlas(args.atlas, name => pages.get(name));
    if (args.modern) for (const page of atlas.pages) page.setTexture(pages.get(page.name));
    const parser = new s.SkeletonJson(new s.AtlasAttachmentLoader(atlas));
    const data = parser.readSkeletonData(args.data);
    const skeleton = new s.Skeleton(data);
    const state = new s.AnimationState(new s.AnimationStateData(data));
    state.setAnimation(0,args.action,true);
    const ticks = Math.round(args.time*60);
    for (let i=0;i<=ticks;i++) {
        if (i) state.update(1/60);
        state.apply(skeleton);
        if (args.modern) {
            skeleton.time = Math.fround(i/60);
            skeleton.updateWorldTransform(i ? s.Physics.update : s.Physics.reset);
        } else skeleton.updateWorldTransform();
    }
    const shader = web.Shader.newTwoColoredTextured(ctx);
    const batch = new web.PolygonBatcher(ctx, true);
    const renderer = new web.SkeletonRenderer(ctx, true);
    renderer.premultipliedAlpha = args.pma;
    const [scale,x,y] = args.matrix;
    shader.bind();
    shader.setUniformi(web.Shader.SAMPLER,0);
    shader.setUniform4x4f(web.Shader.MVP_MATRIX,new Float32Array([
        2*scale/w,0,0,0, 0,2*scale/h,0,0, 0,0,1,0, 2*x/w-1,1-2*y/h,0,1]));
    gl.viewport(0,0,w,h);
    gl.clearColor(0,0,0,0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    batch.begin(shader);
    renderer.draw(batch,skeleton);
    batch.end();
    shader.unbind();
    const pixels = new Uint8Array(w*h*4);
    gl.readPixels(0,0,w,h,gl.RGBA,gl.UNSIGNED_BYTE,pixels);
    if (gl.getError()) throw Error("Reference WebGL render failed");
    let encoded="";
    for (let i=0;i<pixels.length;i+=8192) encoded+=String.fromCharCode(...pixels.subarray(i,i+8192));
    return btoa(encoded);
}
