// QODE's Compose preview renderer. QODE compiles this file with a JDK's javac (against layoutlib and its API) the first
// time a preview is shown and runs it as a long-lived helper process; nothing of it is in the user's project.
//
// It renders @Preview functions the way Android Studio does: layoutlib (the Android framework built for the desktop JVM)
// inflates ui-tooling's ComposeViewAdapter with tools:composableName, which calls the function by reflection from the
// module's compiled classes, and the frame is drawn into an image.
//
// Protocol: one JSON object per line on stdin, one reply per line on stdout prefixed with "QODE-PREVIEW " (anything else
// on stdout or stderr is log). Commands:
//   {"cmd":"init","runtime":<layoutlib runtime dir>,"res":<framework res dir>}               → {"type":"ready"}
//   {"cmd":"project", "namespace", "libraryJars":[], "libraryRes":[], "projectJars":[], "projectDirs":[], "res":[],
//    "extraJars":[], "theme"}                                                                  (no reply)
//   {"cmd":"render","id","composable","provider","out", "widthDp","heightDp","screenWidthDp","screenHeightDp","dpi",
//    "showBackground","background","uiMode","fontScale","locale","fill"}                     → {"type":"rendered",…}
//   {"cmd":"quit"}
//
// The resource resolver follows sdk-common's ResourceResolver (Apache License 2.0, The Android Open Source Project).
import com.android.ide.common.rendering.api.*;
import com.android.layoutlib.bridge.Bridge;
import com.android.layoutlib.bridge.android.RenderParamsFlags;
import com.android.resources.*;

import org.json.JSONArray;
import org.json.JSONObject;
import org.kxml2.io.KXmlParser;
import org.w3c.dom.*;
import org.xmlpull.v1.XmlPullParser;

import javax.imageio.ImageIO;
import javax.xml.parsers.DocumentBuilderFactory;
import java.awt.image.BufferedImage;
import java.io.*;
import java.lang.reflect.*;
import java.net.URL;
import java.net.URLClassLoader;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.zip.*;

public final class QodePreview {
    static int api = 36;

    // ================================================================ resources

    // Which folders apply to the rendered configuration, and how well. A folder whose qualifiers do not match (another
    // language, land, sw600dp, watch, …) is left out; of the rest, the best one wins per resource: language, then night
    // mode, then density, then the highest API level (Android's order of precedence for these qualifiers).
    static final class Config {
        final boolean night;
        final int dpi;
        final String language, region; // "" = default
        Config(boolean night, int dpi, String language, String region) {
            this.night = night; this.dpi = dpi; this.language = language; this.region = region;
        }
        String key() { return night + "/" + dpi + "/" + language + "-" + region; }

        static final List<String> DENSITIES = List.of("ldpi", "mdpi", "tvdpi", "hdpi", "xhdpi", "xxhdpi", "xxxhdpi", "nodpi", "anydpi");
        static final Set<String> PHONE = Set.of("port", "notround", "finger", "nokeys", "keysexposed", "keyssoft", "ldltr", "long",
                                                "normal", "notlong", "lowdr", "nowidecg", "nonav", "navhidden", "touchscreen");

        // {language, night, density, version}, or null when the folder does not apply.
        int[] rank(String folder) {
            String[] parts = folder.split("-");
            int lang = 0, night = 0, dens = 0, ver = 0;
            boolean densSeen = false;
            for (int i = 1; i < parts.length; i++) {
                String q = parts[i];
                if (q.equals("night")) { if (!this.night) return null; night = 1; }
                else if (q.equals("notnight")) { if (this.night) return null; night = 1; }
                else if (q.matches("v\\d+")) { ver = Integer.parseInt(q.substring(1)); if (ver > api) return null; }
                else if (DENSITIES.contains(q)) { densSeen = true; dens = densityScore(q); }
                else if (PHONE.contains(q)) { }
                else if (q.matches("[a-z]{2,3}")) { if (!q.equals(language)) return null; lang += 2; }
                else if (q.matches("r[A-Z]{2}")) { if (!q.substring(1).equals(region)) return null; lang += 1; }
                else if (q.startsWith("b+")) {
                    String[] tag = q.substring(2).split("\\+");
                    if (!tag[0].equals(language)) return null;
                    lang += 2;
                    if (tag.length > 1) { if (!tag[tag.length - 1].equals(region)) return null; lang += 1; }
                }
                else return null;
            }
            if (!densSeen) dens = densityScore("mdpi") - 1; // no qualifier: mdpi, just behind an explicit one
            return new int[] { lang, night, dens, ver };
        }
        static int dpiOf(String q) {
            switch (q) {
                case "ldpi": return 120; case "mdpi": return 160; case "tvdpi": return 213; case "hdpi": return 240;
                case "xhdpi": return 320; case "xxhdpi": return 480; case "xxxhdpi": return 640; default: return 0;
            }
        }
        int densityScore(String q) {
            if (q.equals("anydpi")) return 100000;
            if (q.equals("nodpi")) return 20000;
            int d = dpiOf(q);
            if (d == dpi) return 50000;
            if (d > dpi) return 40000 - (d - dpi);
            return 30000 - (dpi - d);
        }
        static int cmp(int[] a, int[] b) {
            for (int i = 0; i < a.length; i++) if (a[i] != b[i]) return Integer.compare(a[i], b[i]);
            return 0;
        }
    }

    // Resources of one namespace (the framework's, or a project's with its libraries) for one configuration.
    static final class Table {
        final Map<ResourceType, Map<String, ResourceValue>> types = new EnumMap<>(ResourceType.class);
        final Map<String, Map<String, Integer>> enums = new HashMap<>(); // the framework's attr enum / flag values
        final ResourceNamespace ns;
        final Config config;
        Table(ResourceNamespace ns, Config config) { this.ns = ns; this.config = config; }

        Map<String, ResourceValue> map(ResourceType t) { return types.computeIfAbsent(t, k -> new HashMap<>()); }
        Table copy() {
            Table t = new Table(ns, config);
            for (Map.Entry<ResourceType, Map<String, ResourceValue>> e : types.entrySet()) t.types.put(e.getKey(), new HashMap<>(e.getValue()));
            return t;
        }

        // Loads a res/ folder; what it declares replaces what earlier folders declared.
        void load(Path res, boolean collectEnums) throws Exception {
            if (!Files.isDirectory(res)) return;
            List<Path> folders = new ArrayList<>();
            try (DirectoryStream<Path> ds = Files.newDirectoryStream(res)) { for (Path p : ds) if (Files.isDirectory(p)) folders.add(p); }
            List<Object[]> values = new ArrayList<>();
            Map<String, Object[]> files = new HashMap<>(); // "type/name" → {rank, file, density qualifier, type, name}
            for (Path f : folders) {
                String name = f.getFileName().toString();
                int[] r = config.rank(name);
                if (r == null) continue;
                String typeName = name.split("-")[0];
                if (typeName.equals("values")) { values.add(new Object[] { r, f }); continue; }
                ResourceType type = ResourceType.fromFolderName(typeName);
                if (type == null) continue;
                String dq = null;
                for (String q : name.split("-")) if (Config.DENSITIES.contains(q)) dq = q;
                try (DirectoryStream<Path> ds = Files.newDirectoryStream(f)) {
                    for (Path file : ds) {
                        String fn = file.getFileName().toString();
                        if (fn.startsWith(".")) continue;
                        int dot = fn.indexOf('.');
                        String rn = dot < 0 ? fn : fn.substring(0, dot);
                        String key = type.getName() + "/" + rn;
                        Object[] old = files.get(key);
                        if (old == null || Config.cmp((int[]) old[0], r) < 0) files.put(key, new Object[] { r, file, dq, type, rn });
                    }
                }
                if (type == ResourceType.LAYOUT || type == ResourceType.MENU) collectIds(f);
            }
            for (Object[] e : files.values()) {
                ResourceType type = (ResourceType) e[3];
                String rn = (String) e[4];
                String path = e[1].toString();
                String dq = (String) e[2];
                ResourceValue v = dq != null && Config.dpiOf(dq) > 0
                    ? new DensityBasedResourceValueImpl(ns, type, rn, path, Density.create(Config.dpiOf(dq)), null)
                    : new ResourceValueImpl(ns, type, rn, path, null);
                map(type).put(rn, v);
            }
            values.sort((a, b) -> Config.cmp((int[]) a[0], (int[]) b[0]));
            for (Object[] v : values) {
                List<Path> list = new ArrayList<>();
                try (DirectoryStream<Path> ds = Files.newDirectoryStream((Path) v[1], "*.xml")) { ds.forEach(list::add); }
                Collections.sort(list);
                int[] r = (int[]) v[0];
                for (Path x : list) parseValues(x, collectEnums && r[0] == 0 && r[1] == 0 && r[3] == 0);
            }
        }

        // @+id/ names declared in layouts and menus.
        void collectIds(Path folder) {
            try (DirectoryStream<Path> ds = Files.newDirectoryStream(folder, "*.xml")) {
                for (Path file : ds) {
                    String text = new String(Files.readAllBytes(file), StandardCharsets.UTF_8);
                    int at = 0;
                    while ((at = text.indexOf("@+id/", at)) >= 0) {
                        int end = at + 5;
                        while (end < text.length() && (Character.isLetterOrDigit(text.charAt(end)) || text.charAt(end) == '_' || text.charAt(end) == '.')) end++;
                        String id = text.substring(at + 5, end);
                        if (!id.isEmpty()) map(ResourceType.ID).putIfAbsent(id, new ResourceValueImpl(ns, ResourceType.ID, id, null, null));
                        at = end;
                    }
                }
            } catch (IOException e) { }
        }

        static final DocumentBuilderFactory DBF = DocumentBuilderFactory.newInstance();

        void parseValues(Path file, boolean collectEnums) {
            Document doc;
            try (InputStream in = Files.newInputStream(file)) { doc = DBF.newDocumentBuilder().parse(in); }
            catch (Exception e) { System.err.println("QODE: cannot read " + file + ": " + e); return; }
            Element root = doc.getDocumentElement();
            if (root == null || !root.getTagName().equals("resources")) return;
            for (Node n = root.getFirstChild(); n != null; n = n.getNextSibling()) {
                if (!(n instanceof Element)) continue;
                Element e = (Element) n;
                String tag = e.getTagName();
                String name = e.getAttribute("name");
                if (name.isEmpty()) continue;
                switch (tag) {
                    case "string": {
                        String raw = e.getTextContent();
                        map(ResourceType.STRING).put(name, new TextResourceValueImpl(ns, name, unescape(raw), raw, null));
                        break;
                    }
                    case "style": {
                        String parent = e.hasAttribute("parent") ? e.getAttribute("parent") : null;
                        StyleResourceValueImpl s = new StyleResourceValueImpl(ns, name, parent, null);
                        for (Node c = e.getFirstChild(); c != null; c = c.getNextSibling())
                            if (c instanceof Element && ((Element) c).getTagName().equals("item"))
                                s.addItem(new StyleItemResourceValueImpl(ns, ((Element) c).getAttribute("name"), c.getTextContent().trim(), null));
                        map(ResourceType.STYLE).put(name, s);
                        break;
                    }
                    case "attr":
                        defineAttr(e, collectEnums);
                        break;
                    case "declare-styleable": {
                        StyleableResourceValueImpl st = new StyleableResourceValueImpl(ns, name, null, null);
                        for (Node c = e.getFirstChild(); c != null; c = c.getNextSibling())
                            if (c instanceof Element && ((Element) c).getTagName().equals("attr")) {
                                AttrResourceValueImpl a = defineAttr((Element) c, collectEnums);
                                if (a != null) st.addValue(a);
                            }
                        map(ResourceType.STYLEABLE).put(name, st);
                        break;
                    }
                    case "array": case "string-array": case "integer-array": {
                        ArrayResourceValueImpl a = new ArrayResourceValueImpl(ns, name, null);
                        for (Node c = e.getFirstChild(); c != null; c = c.getNextSibling())
                            if (c instanceof Element) a.addElement(unescape(c.getTextContent()));
                        map(ResourceType.ARRAY).put(name, a);
                        break;
                    }
                    case "plurals": {
                        PluralsResourceValueImpl p = new PluralsResourceValueImpl(ns, name, null, null);
                        for (Node c = e.getFirstChild(); c != null; c = c.getNextSibling())
                            if (c instanceof Element) p.addPlural(((Element) c).getAttribute("quantity"), unescape(c.getTextContent()));
                        map(ResourceType.PLURALS).put(name, p);
                        break;
                    }
                    case "item": {
                        ResourceType t = ResourceType.fromXmlValue(e.getAttribute("type"));
                        if (t != null) map(t).put(name, new ResourceValueImpl(ns, t, name, e.getTextContent().trim(), null));
                        break;
                    }
                    default: {
                        ResourceType t = ResourceType.fromXmlTagName(tag);
                        if (t != null && t != ResourceType.PUBLIC)
                            map(t).put(name, new ResourceValueImpl(ns, t, name, e.getTextContent().trim(), null));
                    }
                }
            }
        }

        AttrResourceValueImpl defineAttr(Element e, boolean collectEnums) {
            String name = e.getAttribute("name");
            if (name.startsWith("android:")) return null; // the framework's: already defined there
            Map<String, ResourceValue> attrs = map(ResourceType.ATTR);
            boolean hasValues = false;
            for (Node c = e.getFirstChild(); c != null; c = c.getNextSibling()) if (c instanceof Element) hasValues = true;
            ResourceValue old = attrs.get(name);
            if (old instanceof AttrResourceValueImpl && !hasValues) return (AttrResourceValueImpl) old;
            AttrResourceValueImpl a = new AttrResourceValueImpl(ns, name, null);
            Map<String, Integer> vals = new LinkedHashMap<>();
            for (Node c = e.getFirstChild(); c != null; c = c.getNextSibling()) {
                if (!(c instanceof Element)) continue;
                Element ce = (Element) c;
                if (!ce.getTagName().equals("enum") && !ce.getTagName().equals("flag")) continue;
                try {
                    int v = (int) Long.decode(ce.getAttribute("value").trim()).longValue();
                    a.addValue(ce.getAttribute("name"), v, null);
                    vals.put(ce.getAttribute("name"), v);
                } catch (NumberFormatException x) { }
            }
            attrs.put(name, a);
            if (collectEnums && !vals.isEmpty()) enums.put(name, vals);
            return a;
        }

        // aapt2's string rules, short of styling spans: quotes keep whitespace, backslash escapes, other whitespace runs
        // collapse to one space.
        static String unescape(String s) {
            if (s == null) return "";
            StringBuilder b = new StringBuilder();
            boolean quoted = false, space = false;
            String t = s.trim();
            for (int i = 0; i < t.length(); i++) {
                char c = t.charAt(i);
                if (c == '"') { quoted = !quoted; continue; }
                if (c == '\\' && i + 1 < t.length()) {
                    char n = t.charAt(++i);
                    if (n == 'u' && i + 4 < t.length()) {
                        try { b.append((char) Integer.parseInt(t.substring(i + 1, i + 5), 16)); i += 4; space = false; continue; }
                        catch (NumberFormatException x) { }
                    }
                    b.append(n == 'n' ? '\n' : n == 't' ? '\t' : n);
                    space = false;
                    continue;
                }
                if (!quoted && Character.isWhitespace(c)) { if (!space) b.append(' '); space = true; continue; }
                space = false;
                b.append(c);
            }
            return b.toString();
        }
    }

    static final class Resolver extends RenderResources {
        final Map<ResourceNamespace, Table> tables = new HashMap<>();
        final StyleResourceValue defaultTheme;
        final List<StyleResourceValue> themes = new ArrayList<>();
        final Map<ResourceReference, StyleResourceValue> parents = new HashMap<>();

        Resolver(Table framework, Table project, ResourceReference theme) {
            tables.put(ResourceNamespace.ANDROID, framework);
            tables.put(ResourceNamespace.RES_AUTO, project);
            for (Table t : tables.values()) {
                Map<String, ResourceValue> styles = t.types.get(ResourceType.STYLE);
                if (styles == null) continue;
                for (ResourceValue v : styles.values()) {
                    StyleResourceValue s = (StyleResourceValue) v;
                    ResourceReference p = s.getParentStyle();
                    if (p == null) continue;
                    ResourceValue pv = get(p);
                    if (pv instanceof StyleResourceValue) parents.put(s.asReference(), (StyleResourceValue) pv);
                }
            }
            ResourceValue t = theme == null ? null : get(theme);
            defaultTheme = t instanceof StyleResourceValue ? (StyleResourceValue) t : null;
            clearStyles();
        }
        ResourceValue get(ResourceReference r) {
            Table t = tables.get(r.getNamespace());
            if (t == null) return null;
            Map<String, ResourceValue> m = t.types.get(r.getResourceType());
            return m == null ? null : m.get(r.getName());
        }
        @Override public StyleResourceValue getDefaultTheme() { return defaultTheme; }
        @Override public void applyStyle(StyleResourceValue t, boolean primary) { if (t != null) { if (primary) themes.add(0, t); else themes.add(t); } }
        @Override public void clearStyles() { themes.clear(); if (defaultTheme != null) themes.add(defaultTheme); }
        @Override public void clearAllThemes() { themes.clear(); }
        @Override public List<StyleResourceValue> getAllThemes() { return new ArrayList<>(themes); }
        @Override public StyleItemResourceValue findItemInStyle(StyleResourceValue style, ResourceReference attr) {
            for (int d = 0; d < 50 && style != null; d++) {
                StyleItemResourceValue it = style.getItem(attr);
                if (it != null) return it;
                style = parents.get(style.asReference());
            }
            return null;
        }
        @Override public ResourceValue findItemInTheme(ResourceReference attr) {
            for (StyleResourceValue t : new ArrayList<>(themes)) {
                ResourceValue v = findItemInStyle(t, attr);
                if (v != null) return v;
            }
            return null;
        }
        @Override public ResourceValue getUnresolvedResource(ResourceReference r) { return get(r); }
        @Override public ResourceValue getResolvedResource(ResourceReference r) { return resolveResValue(get(r)); }
        @Override public StyleResourceValue getStyle(ResourceReference r) { ResourceValue v = get(r); return v instanceof StyleResourceValue ? (StyleResourceValue) v : null; }
        @Override public StyleResourceValue getParent(StyleResourceValue s) { return parents.get(s.asReference()); }
        @Override public ResourceValue dereference(ResourceValue value) {
            ResourceReference ref = value.getReference();
            if (ref == null || value.getValue() == null) return null;
            if (value.getValue().startsWith("?")) return ref.getResourceType() == ResourceType.ATTR ? findItemInTheme(ref) : null;
            if (ref.getResourceType() == ResourceType.AAPT) return new ResourceValueImpl(ref, ref.getName().substring("_aapt_".length()));
            return get(ref);
        }
        @Override public ResourceValue resolveResValue(ResourceValue v) {
            if (v == null) return null;
            for (int d = 0; d < 50; d++) {
                if (v.getValue() == null || v instanceof ArrayResourceValue) return v;
                ResourceValue r = dereference(v);
                if (r == null || r.equals(v)) return v;
                v = r;
            }
            return v;
        }
    }

    // ================================================================ class loading

    // The libraries (and the R classes, which a non-namespaced build generates for every library in the app's R.jar):
    // kept while they do not change. layoutlib keeps the platform's android.os.Build as android.os._Original_Build (its
    // values come from build.prop); code compiled against android.jar asks for android.os.Build: the same class files
    // under the other name.
    static final class LibraryLoader extends URLClassLoader {
        static final String FROM = "android/os/_Original_Build", TO = "android/os/Build";
        LibraryLoader(URL[] urls, ClassLoader parent) { super(urls, parent); }
        @Override protected Class<?> findClass(String name) throws ClassNotFoundException {
            if (name.equals("android.os.Build") || name.startsWith("android.os.Build$")) {
                String res = FROM + name.substring("android.os.Build".length()) + ".class";
                try (InputStream in = getParent().getResourceAsStream(res)) {
                    if (in == null) throw new ClassNotFoundException(name);
                    byte[] b = renameInConstantPool(in.readAllBytes(), FROM, TO);
                    return defineClass(name, b, 0, b.length);
                } catch (IOException e) { throw new ClassNotFoundException(name, e); }
            }
            return super.findClass(name);
        }
    }

    // Rewrites the UTF-8 constants of a class file (class names, descriptors, signatures).
    static byte[] renameInConstantPool(byte[] c, String from, String to) throws IOException {
        DataInputStream in = new DataInputStream(new ByteArrayInputStream(c));
        ByteArrayOutputStream bo = new ByteArrayOutputStream(c.length + 256);
        DataOutputStream out = new DataOutputStream(bo);
        out.writeInt(in.readInt());
        out.writeShort(in.readUnsignedShort());
        out.writeShort(in.readUnsignedShort());
        int count = in.readUnsignedShort();
        out.writeShort(count);
        for (int i = 1; i < count; i++) {
            int tag = in.readUnsignedByte();
            out.writeByte(tag);
            switch (tag) {
                case 1: out.writeUTF(in.readUTF().replace(from, to)); break;
                case 3: case 4: case 9: case 10: case 11: case 12: case 17: case 18: out.writeInt(in.readInt()); break;
                case 5: case 6: out.writeLong(in.readLong()); i++; break;
                case 7: case 8: case 16: case 19: case 20: out.writeShort(in.readUnsignedShort()); break;
                case 15: out.writeByte(in.readUnsignedByte()); out.writeShort(in.readUnsignedShort()); break;
                default: throw new IOException("constant pool tag " + tag);
            }
        }
        out.write(in.readAllBytes());
        return bo.toByteArray();
    }

    // ================================================================ layoutlib callback

    static final class Parser extends KXmlParser implements ILayoutPullParser {
        @Override public Object getViewCookie() { return null; }
        @Override public ResourceNamespace getLayoutNamespace() { return ResourceNamespace.RES_AUTO; }
    }

    // Resource ids from the R classes, both ways.
    static final class Ids {
        final Map<Integer, ResourceReference> byId = new HashMap<>();
        final Map<ResourceReference, Integer> ids = new HashMap<>();
        int next = 0x7fff0000;

        void read(Path rJar, ClassLoader loader) {
            try (ZipFile z = new ZipFile(rJar.toFile())) {
                for (Enumeration<? extends ZipEntry> en = z.entries(); en.hasMoreElements();) {
                    String n = en.nextElement().getName();
                    int i = n.lastIndexOf("/R$");
                    if (i < 0 || !n.endsWith(".class")) continue;
                    ResourceType t = ResourceType.fromClassName(n.substring(i + 3, n.length() - 6));
                    if (t == null || t == ResourceType.STYLEABLE) continue;
                    Class<?> c = Class.forName(n.substring(0, n.length() - 6).replace('/', '.'), false, loader);
                    for (Field f : c.getDeclaredFields()) {
                        if (!Modifier.isStatic(f.getModifiers()) || f.getType() != int.class) continue;
                        f.setAccessible(true);
                        int id = f.getInt(null);
                        String name = t == ResourceType.STYLE ? f.getName().replace('_', '.') : f.getName();
                        ResourceReference r = new ResourceReference(ResourceNamespace.RES_AUTO, t, name);
                        byId.putIfAbsent(id, r);
                        ids.putIfAbsent(r, id);
                    }
                }
            } catch (Exception e) { System.err.println("QODE: cannot read " + rJar + ": " + e); }
        }
    }

    static final class Callback extends LayoutlibCallback {
        final ClassLoader loader;
        final String pkg;
        final Ids ids;
        Callback(ClassLoader loader, String pkg, Ids ids) { this.loader = loader; this.pkg = pkg; this.ids = ids; }

        @Override public Object loadView(String name, Class[] sig, Object[] args) throws Exception {
            Constructor<?> k = loader.loadClass(name).getConstructor(sig);
            k.setAccessible(true);
            return k.newInstance(args);
        }
        @Override public ResourceReference resolveResourceId(int id) { return ids.byId.get(id); }
        @Override public int getOrGenerateResourceId(ResourceReference r) {
            synchronized (ids) {
                Integer id = ids.ids.get(r);
                if (id == null) { id = ++ids.next; ids.ids.put(r, id); ids.byId.put(id, r); }
                return id;
            }
        }
        @Override public ILayoutPullParser getParser(ResourceValue v) {
            try {
                Parser p = new Parser();
                p.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, true);
                p.setInput(new FileInputStream(v.getValue()), "UTF-8");
                return p;
            } catch (Exception e) { return null; }
        }
        @Override public AdapterBinding getAdapterBinding(Object o, Map<String, String> m) { return null; }
        @Override public ActionBarCallback getActionBarCallback() { return new ActionBarCallback(); }
        @Override public String getApplicationId() { return pkg; }
        @Override public String getResourcePackage() { return pkg; }
        @Override public Class<?> findClass(String name) throws ClassNotFoundException { return loader.loadClass(name); }
        @Override public XmlPullParser createXmlParserForPsiFile(String f) { return createXmlParserForFile(f); }
        @Override public XmlPullParser createXmlParserForFile(String f) {
            try {
                KXmlParser p = new KXmlParser();
                p.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, true);
                p.setInput(new FileInputStream(f), "UTF-8");
                return p;
            } catch (Exception e) { return null; }
        }
        @Override public XmlPullParser createXmlParser() {
            KXmlParser p = new KXmlParser();
            try { p.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, true); } catch (Exception e) { }
            return p;
        }
    }

    // Errors of the current render (a composable's exception reaches layoutlib's log), the rest to stderr.
    static final class Log implements ILayoutLog {
        final List<Throwable> exceptions = new ArrayList<>();
        final List<String> errors = new ArrayList<>();
        @Override public void warning(String tag, String msg, Object cookie, Object data) { System.err.println("W " + tag + ": " + msg); }
        @Override public void fidelityWarning(String tag, String msg, Throwable t, Object c, Object d) { System.err.println("F " + tag + ": " + msg); }
        @Override public void error(String tag, String msg, Object c, Object d) { System.err.println("E " + tag + ": " + msg); add(msg, null); }
        @Override public void error(String tag, String msg, Throwable t, Object c, Object d) {
            System.err.println("E " + tag + ": " + msg);
            if (t != null) t.printStackTrace();
            add(msg, t);
        }
        @Override public void logAndroidFramework(int p, String tag, String msg) { if (p >= 6) System.err.println("A " + tag + ": " + msg); }
        void add(String msg, Throwable t) {
            if (t != null) { if (!exceptions.contains(t)) exceptions.add(t); }
            else if (msg != null && errors.size() < 20 && !errors.contains(msg)) errors.add(msg);
        }
        void clear() { exceptions.clear(); errors.clear(); }
    }

    // ================================================================ state

    static PrintStream proto;
    static Bridge bridge;
    static Log log = new Log();
    static Path frameworkRes;
    static final Map<String, Table> frameworkTables = new HashMap<>(); // by Config.key()

    static JSONObject project;
    static String libraryKey;      // the library loader's inputs, to see when they change
    static LibraryLoader libraryLoader;
    static Ids ids;
    static final Map<String, Table> libraryTables = new HashMap<>();
    static final Map<String, Boolean> toolingJars = new HashMap<>(); // jar → holds ComposeViewAdapter
    static int rendersOnLoader;

    static void reply(JSONObject o) {
        proto.println("QODE-PREVIEW " + o.toString());
        proto.flush();
    }

    static List<String> strings(JSONObject o, String key) {
        List<String> out = new ArrayList<>();
        JSONArray a = o.optJSONArray(key);
        if (a != null) for (int i = 0; i < a.length(); i++) out.add(a.optString(i));
        return out;
    }

    static boolean holdsComposeViewAdapter(String jar) {
        return toolingJars.computeIfAbsent(jar, j -> {
            if (!j.endsWith(".jar")) return false;
            try (ZipFile z = new ZipFile(j)) { return z.getEntry("androidx/compose/ui/tooling/ComposeViewAdapter.class") != null; }
            catch (IOException e) { return false; }
        });
    }

    static String stamp(String path) {
        File f = new File(path);
        return path + "@" + f.lastModified() + ":" + f.length();
    }

    // ================================================================ commands

    static void init(JSONObject cmd) throws Exception {
        Path runtime = Paths.get(cmd.getString("runtime"));
        frameworkRes = Paths.get(cmd.getString("res"));
        Properties bp = new Properties();
        try (InputStream in = Files.newInputStream(runtime.resolve("build.prop"))) { bp.load(in); }
        Map<String, String> props = new HashMap<>();
        for (String k : bp.stringPropertyNames()) props.put(k, bp.getProperty(k));
        props.put("debug.choreographer.frametime", "false");
        try { api = Integer.parseInt(bp.getProperty("ro.build.version.sdk", "36")); } catch (NumberFormatException e) { }
        Path data = runtime.resolve("data");
        String icu = null;
        try (DirectoryStream<Path> ds = Files.newDirectoryStream(data.resolve("icu"), "icudt*.dat")) { for (Path p : ds) icu = p.toString(); }
        String os = System.getProperty("os.name").toLowerCase(Locale.ROOT);
        String arch = System.getProperty("os.arch").toLowerCase(Locale.ROOT);
        String nativeDir = os.startsWith("windows") ? "win" : os.startsWith("mac") ? (arch.startsWith("x86") ? "mac" : "mac-arm") : "linux";
        Table framework = frameworkTable(new Config(false, 420, "", ""));
        bridge = new Bridge();
        boolean ok = bridge.init(props, data.resolve("fonts").toFile(), data.resolve(nativeDir).resolve("lib64").toString(), icu,
                                 data.resolve("hyphen-data").toString(), new String[] { data.resolve("keyboards").resolve("Generic.kcm").toString() },
                                 framework.enums, log);
        if (!ok) throw new IllegalStateException("layoutlib did not start (Bridge.init failed)");
        Bridge.getLock().lock();
        try { Bridge.setLog(log); } finally { Bridge.getLock().unlock(); }
        JSONObject r = new JSONObject();
        put(r, "type", "ready");
        put(r, "api", api);
        reply(r);
    }

    static Table frameworkTable(Config c) throws Exception {
        // The framework's strings are not translated here (one table per night mode and density is enough).
        Config fc = new Config(c.night, c.dpi, "", "");
        Table t = frameworkTables.get(fc.key());
        if (t == null) {
            t = new Table(ResourceNamespace.ANDROID, fc);
            t.load(frameworkRes, true);
            frameworkTables.put(fc.key(), t);
        }
        return t;
    }

    static void setProject(JSONObject cmd) {
        project = cmd;
        List<String> libs = new ArrayList<>(strings(cmd, "libraryJars"));
        libs.addAll(strings(cmd, "extraJars"));
        StringBuilder key = new StringBuilder();
        for (String l : libs) key.append(l).append('\n');
        for (String j : strings(cmd, "projectJars")) key.append(stamp(j)).append('\n'); // R.jar: ids change with resources
        for (String r : strings(cmd, "libraryRes")) key.append(r).append('\n');
        if (!key.toString().equals(libraryKey)) dropLibraries();
        libraryKey = key.toString();
    }

    static void dropLibraries() {
        if (libraryLoader != null) {
            try { libraryLoader.close(); } catch (IOException e) { }
            if (bridge != null) bridge.clearAllCaches("qode");
        }
        libraryLoader = null;
        ids = null;
        libraryTables.clear();
        rendersOnLoader = 0;
        System.gc();
    }

    static LibraryLoader libraries() throws Exception {
        if (libraryLoader != null) return libraryLoader;
        List<URL> urls = new ArrayList<>();
        List<String> rJars = new ArrayList<>();
        for (String j : strings(project, "libraryJars")) if (!holdsComposeViewAdapter(j)) urls.add(Paths.get(j).toUri().toURL());
        for (String j : strings(project, "extraJars")) urls.add(Paths.get(j).toUri().toURL());
        for (String j : strings(project, "projectJars")) {
            if (Paths.get(j).getFileName().toString().equals("R.jar")) { rJars.add(j); urls.add(Paths.get(j).toUri().toURL()); }
        }
        libraryLoader = new LibraryLoader(urls.toArray(new URL[0]), QodePreview.class.getClassLoader());
        ids = new Ids();
        for (String r : rJars) ids.read(Paths.get(r), libraryLoader);
        return libraryLoader;
    }

    static Table libraryTable(Config c) throws Exception {
        Table t = libraryTables.get(c.key());
        if (t == null) {
            t = new Table(ResourceNamespace.RES_AUTO, c);
            List<String> res = strings(project, "libraryRes");
            // Gradle lists the app's direct dependencies first; a library's resources are overridden by those of the
            // libraries that depend on it: load in reverse.
            for (int i = res.size() - 1; i >= 0; i--) t.load(Paths.get(res.get(i)), false);
            libraryTables.put(c.key(), t);
        }
        return t;
    }

    static void render(JSONObject cmd) {
        JSONObject r = new JSONObject();
        put(r, "type", "rendered");
        put(r, "id", cmd.optInt("id"));
        long t0 = System.nanoTime();
        log.clear();
        RenderSession session = null;
        URLClassLoader appLoader = null;
        try {
            if (project == null) throw new IllegalStateException("no project");
            int dpi = cmd.optInt("dpi", 420);
            int uiMode = cmd.optInt("uiMode", 0);
            boolean night = (uiMode & 0x30) == 0x20;
            String[] locale = cmd.optString("locale", "").replace('_', '-').split("-");
            String language = locale.length > 0 ? locale[0].toLowerCase(Locale.ROOT) : "";
            String region = locale.length > 1 ? locale[locale.length - 1].replaceFirst("^r", "").toUpperCase(Locale.ROOT) : "";
            Config config = new Config(night, dpi, language, region);

            LibraryLoader libs = libraries();
            List<URL> urls = new ArrayList<>();
            for (String d : strings(project, "projectDirs")) urls.add(Paths.get(d).toUri().toURL());
            for (String j : strings(project, "projectJars")) if (!Paths.get(j).getFileName().toString().equals("R.jar")) urls.add(Paths.get(j).toUri().toURL());
            // ui-tooling calls the preview function with Class.forName: it must sit with the module's own classes.
            for (String j : strings(project, "libraryJars")) if (holdsComposeViewAdapter(j)) urls.add(Paths.get(j).toUri().toURL());
            appLoader = new URLClassLoader(urls.toArray(new URL[0]), libs);
            Thread.currentThread().setContextClassLoader(appLoader);

            Table projectTable = libraryTable(config).copy();
            List<String> res = strings(project, "res");
            for (int i = res.size() - 1; i >= 0; i--) projectTable.load(Paths.get(res.get(i)), false); // highest priority first
            String theme = project.optString("theme", "");
            ResourceReference themeRef;
            if (theme.startsWith("@android:style/")) themeRef = ResourceReference.style(ResourceNamespace.ANDROID, theme.substring(15));
            else if (theme.startsWith("@style/")) themeRef = ResourceReference.style(ResourceNamespace.RES_AUTO, theme.substring(7));
            else themeRef = ResourceReference.style(ResourceNamespace.ANDROID, "Theme.Material.Light.NoActionBar");
            Resolver resolver = new Resolver(frameworkTable(config), projectTable, themeRef);
            if (resolver.getDefaultTheme() == null)
                resolver = new Resolver(frameworkTable(config), projectTable, ResourceReference.style(ResourceNamespace.ANDROID, "Theme.Material.Light.NoActionBar"));

            int widthDp = cmd.optInt("widthDp", -1), heightDp = cmd.optInt("heightDp", -1);
            boolean fill = cmd.optBoolean("fill", false);
            StringBuilder xml = new StringBuilder();
            xml.append("<androidx.compose.ui.tooling.ComposeViewAdapter xmlns:android=\"http://schemas.android.com/apk/res/android\" ")
               .append("xmlns:tools=\"http://schemas.android.com/tools\" ")
               .append("android:layout_width=\"").append(fill ? "match_parent" : widthDp > 0 ? widthDp + "dp" : "wrap_content").append("\" ")
               .append("android:layout_height=\"").append(fill ? "match_parent" : heightDp > 0 ? heightDp + "dp" : "wrap_content").append("\" ")
               .append("android:minWidth=\"1px\" android:minHeight=\"1px\" ");
            if (cmd.optBoolean("showBackground", false)) {
                String bg = cmd.optString("background", "");
                xml.append("android:background=\"").append(bg.isEmpty() ? "#ffffffff" : bg).append("\" ");
            }
            xml.append("tools:composableName=\"").append(attr(cmd.getString("composable"))).append("\" ");
            String provider = cmd.optString("provider", "");
            if (!provider.isEmpty())
                xml.append("tools:parameterProviderClass=\"").append(attr(provider)).append("\" tools:parameterProviderIndex=\"")
                   .append(cmd.optInt("providerIndex", 0)).append("\" ");
            xml.append("/>");
            Parser parser = new Parser();
            parser.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, true);
            parser.setInput(new StringReader(xml.toString()));

            int sw = cmd.optInt("screenWidthDp", 411), sh = cmd.optInt("screenHeightDp", 891);
            int pw = Math.round(sw * dpi / 160f), ph = Math.round(sh * dpi / 160f);
            HardwareConfig hw = new HardwareConfig(pw, ph, Density.create(dpi), dpi, dpi, ScreenSize.NORMAL,
                                                   pw > ph ? ScreenOrientation.LANDSCAPE : ScreenOrientation.PORTRAIT, ScreenRound.NOTROUND, false);
            Callback cb = new Callback(appLoader, project.optString("namespace", ""), ids);
            SessionParams params = new SessionParams(parser, fill ? SessionParams.RenderingMode.NORMAL : SessionParams.RenderingMode.SHRINK,
                                                     "qode", hw, resolver, cb, project.optInt("minSdk", 24), api, log);
            params.setForceNoDecor();
            params.setLocale(language.isEmpty() ? "en" : region.isEmpty() ? language : language + "-r" + region);
            params.setRtlSupport(true);
            params.setFontScale((float) cmd.optDouble("fontScale", 1.0));
            if (uiMode != 0) params.setUiMode(uiMode);
            params.setAssetRepository(new AssetRepository());
            params.setFlag(RenderParamsFlags.FLAG_KEY_DISABLE_BITMAP_CACHING, true);
            params.setTimeout(30000);
            if (!cmd.optBoolean("showBackground", false)) params.setTransparentBackground();

            session = bridge.createSession(params);
            Result result = session.getResult();
            BufferedImage image = null;
            if (result.isSuccess()) {
                // Two more frames: LaunchedEffects, recompositions after the first layout, image loading done on the
                // "main" thread.
                long now = 0;
                for (int i = 0; i < 3; i++) {
                    now += 16_000_000L;
                    session.setSystemTimeNanos(now);
                    session.executeCallbacks(now);
                    result = session.render(true);
                    if (!result.isSuccess()) break;
                }
                RecyclableImage ri = session.getRecyclableImage();
                if (ri != null && ri.isValid()) image = ri.getCopy();
                if (image == null) image = session.getImage();
            }
            if (!result.isSuccess() && result.getException() != null) log.add(result.getErrorMessage(), result.getException());
            else if (!result.isSuccess()) log.add(result.getErrorMessage() != null ? result.getErrorMessage() : result.getStatus().toString(), null);

            if (image != null) {
                Path out = Paths.get(cmd.getString("out"));
                Files.createDirectories(out.getParent());
                Path tmp = out.resolveSibling(out.getFileName() + ".tmp");
                ImageIO.write(image, "png", tmp.toFile());
                Files.move(tmp, out, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
                put(r, "out", out.toString());
                put(r, "width", image.getWidth());
                put(r, "height", image.getHeight());
            }
            List<ViewInfo> roots = session.getRootViews(); // null when inflating failed
            if (roots != null && !roots.isEmpty() && roots.get(0).getViewObject() != null) {
                Object adapter = roots.get(0).getViewObject();
                JSONArray views = new JSONArray();
                viewInfos(adapter, views);
                put(r, "views", views);
                put(r, "count", providerCount(adapter, provider, appLoader));
            }
            put(r, "ok", image != null && log.exceptions.isEmpty() && result.isSuccess());
        } catch (Throwable e) {
            log.add(e.toString(), e);
            put(r, "ok", false);
        } finally {
            if (session != null) { try { session.dispose(); } catch (Throwable e) { } }
            Thread.currentThread().setContextClassLoader(QodePreview.class.getClassLoader());
            if (appLoader != null) { try { appLoader.close(); } catch (IOException e) { } }
        }
        JSONArray errors = new JSONArray();
        for (Throwable t : log.exceptions) errors.put(describe(t));
        for (String e : log.errors) { JSONObject o = new JSONObject(); put(o, "message", e); errors.put(o); }
        put(r, "errors", errors);
        put(r, "ms", (System.nanoTime() - t0) / 1_000_000);
        // Each render leaves the module's classes of the last one behind in Compose's caches; start the libraries
        // afresh now and then, and when memory runs short.
        Runtime rt = Runtime.getRuntime();
        long used = rt.totalMemory() - rt.freeMemory();
        if (++rendersOnLoader >= 40 || used > rt.maxMemory() * 0.7) dropLibraries();
        put(r, "memoryMb", used / (1024 * 1024));
        reply(r);
    }

    // Android's org.json declares JSONException on put (only thrown for NaN numbers and null keys).
    static JSONObject put(JSONObject o, String key, Object value) {
        try { o.put(key, value); } catch (org.json.JSONException e) { }
        return o;
    }

    static String attr(String s) { return s.replace("&", "&amp;").replace("\"", "&quot;").replace("<", "&lt;").replace("$", "&#36;"); }

    // The exception that stopped a composable, its innermost cause first: what to show the user.
    static JSONObject describe(Throwable t) {
        Throwable root = t;
        while (root.getCause() != null && root.getCause() != root) root = root.getCause();
        // layoutlib and ui-tooling wrap the composable's exception (InvocationTargetException, …): show the cause.
        JSONObject o = new JSONObject();
        put(o, "message", root.toString());
        JSONArray frames = new JSONArray();
        for (StackTraceElement e : root.getStackTrace()) {
            if (frames.length() >= 40) break;
            JSONObject f = new JSONObject();
            put(f, "class", e.getClassName());
            put(f, "method", e.getMethodName());
            put(f, "file", e.getFileName() == null ? "" : e.getFileName());
            put(f, "line", e.getLineNumber());
            frames.put(f);
        }
        put(o, "frames", frames);
        return o;
    }

    // ui-tooling's ViewInfo tree (source file, line and bounds of every composable in the preview), flattened.
    static void viewInfos(Object adapter, JSONArray out) {
        try {
            Field f = adapter.getClass().getDeclaredField("viewInfos");
            f.setAccessible(true);
            Object list = f.get(adapter);
            if (list instanceof List) for (Object v : (List<?>) list) viewInfo(v, 0, out);
        } catch (Throwable e) { System.err.println("QODE: no view infos: " + e); }
    }

    static void viewInfo(Object v, int depth, JSONArray out) throws Exception {
        if (out.length() > 4000) return;
        Class<?> c = v.getClass();
        String file = (String) c.getMethod("getFileName").invoke(v);
        int line = (Integer) c.getMethod("getLineNumber").invoke(v);
        Object b = c.getMethod("getBounds").invoke(v);
        Class<?> bc = b.getClass();
        int l = (Integer) bc.getMethod("getLeft").invoke(b), t = (Integer) bc.getMethod("getTop").invoke(b);
        int rr = (Integer) bc.getMethod("getRight").invoke(b), bb = (Integer) bc.getMethod("getBottom").invoke(b);
        if (file != null && !file.isEmpty() && line > 0 && rr > l && bb > t) {
            JSONObject o = new JSONObject();
            put(o, "file", file);
            put(o, "line", line);
            put(o, "depth", depth);
            put(o, "l", l); put(o, "t", t); put(o, "r", rr); put(o, "b", bb);
            out.put(o);
        }
        Object children = c.getMethod("getChildren").invoke(v);
        if (children instanceof List) for (Object ch : (List<?>) children) viewInfo(ch, depth + 1, out);
    }

    // How many values a @PreviewParameter provider gives (its `count`, else its sequence's length), at most 25.
    static int providerCount(Object adapter, String provider, ClassLoader loader) {
        if (provider.isEmpty()) return 1;
        try {
            Class<?> c = Class.forName(provider, true, loader);
            Constructor<?> k = c.getDeclaredConstructor();
            k.setAccessible(true);
            Object p = k.newInstance();
            try { return Math.min(25, (Integer) c.getMethod("getCount").invoke(p)); } catch (NoSuchMethodException e) { }
            Object seq = c.getMethod("getValues").invoke(p);
            Iterator<?> it = (Iterator<?>) seq.getClass().getMethod("iterator").invoke(seq);
            int n = 0;
            while (it.hasNext() && n < 25) { it.next(); n++; }
            return n;
        } catch (Throwable e) { return 1; }
    }

    public static void main(String[] args) throws Exception {
        proto = new PrintStream(new FileOutputStream(FileDescriptor.out), true, "UTF-8");
        System.setOut(System.err); // what the app and layoutlib print must not reach the protocol
        BufferedReader in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
        String line;
        while ((line = in.readLine()) != null) {
            line = line.trim();
            if (line.isEmpty()) continue;
            JSONObject cmd;
            try { cmd = new JSONObject(line); } catch (Exception e) { System.err.println("QODE: bad command: " + line); continue; }
            String what = cmd.optString("cmd");
            try {
                if (what.equals("init")) init(cmd);
                else if (what.equals("project")) setProject(cmd);
                else if (what.equals("render")) render(cmd);
                else if (what.equals("quit")) break;
            } catch (Throwable e) {
                e.printStackTrace();
                JSONObject r = new JSONObject();
                put(r, "type", "error");
                put(r, "cmd", what);
                put(r, "message", e.toString());
                reply(r);
            }
        }
        System.exit(0);
    }
}
