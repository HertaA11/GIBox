package com.gibox.tool;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.*;

/** Packages the original texture INI and DLL-independent lists supplied by the mod. */
final class TextureIni {
    private static final int MAX_FILES = 32, MAX_BYTES = 2 << 20;
    private final File root;
    private final LinkedHashMap<File,String> sources = new LinkedHashMap<>();
    final Map<String,File> files = new HashMap<>();
    private final Map<String,File> buffers = new LinkedHashMap<>();
    boolean hasOverrides;
    private int bytes;

    private TextureIni(File root) throws Exception { this.root=root.getCanonicalFile(); }

    private static String lower(String value) { return value.toLowerCase(Locale.ROOT); }

    static boolean geometryAsset(String filename) {
        return lower(filename).matches(".*\\.(ib|vb[0-9]*|buf|bin)");
    }

    static TextureIni read(File root,File entry,Map<String,Object> doc,StringBuilder log) throws Exception {
        TextureIni ini=new TextureIni(root);
        ini.add(entry.getCanonicalFile(),log);
        List<File> helpers=ModConfig.allInis(root);
        helpers.sort(Comparator.comparing(File::getAbsolutePath));
        for(File helper:helpers){
            File file=helper.getCanonicalFile();
            if(ini.sources.containsKey(file)||!Importer.inside(file,root))continue;
            String source=ModConfig.source(file);
            String low=lower(source);
            if(namespace(source,"").isEmpty()||!low.contains("[commandlist")||
                low.contains("[textureoverride")||low.contains("[shaderoverride")||low.contains("[customshader"))continue;
            ini.add(file,log);
        }
        @SuppressWarnings("unchecked")
        List<Object> resources=(List<Object>)doc.get("resources");
        Map<String,Integer> rows=new HashMap<>();
        for(int i=0;i<resources.size();i++)rows.put((String)((Map<?,?>)resources.get(i)).get("name"),i);
        for(Map.Entry<File,String> source:ini.sources.entrySet()){
            File file=source.getKey();
            boolean primary=file.equals(entry.getCanonicalFile());
            String ns=namespace(source.getValue(),primary?"":ini.path(file));
            String section="";
            Set<String> seen=new HashSet<>();
            for(String raw:source.getValue().split("\\R")){
                String line=raw.trim();
                if(line.startsWith("[")){
                    int end=line.indexOf(']');
                    section=end<0?"":lower(line.substring(1,end).trim());
                    ini.hasOverrides|=section.startsWith("textureoverride")||section.startsWith("shaderoverride");
                    continue;
                }
                int eq=line.indexOf('=');
                if(!section.startsWith("resource")||eq<0||!line.substring(0,eq).trim().equalsIgnoreCase("filename")||!seen.add(section))continue;
                String path=line.substring(eq+1).replace("\"","").trim();
                boolean geometry=geometryAsset(path);
                if(!geometry&&!lower(path).endsWith(".dds")&&!lower(path).endsWith(".png"))continue;
                String resource=ns.isEmpty()?section:"resource\\"+lower(ns)+"\\"+section.substring(8);
                try{
                    File asset=TextureDiag.resolve(ini.root,file.getParentFile(),path);
                    if(!asset.isFile())continue;
                    if(geometry){
                        ini.buffers.putIfAbsent(resource,asset);
                        continue;
                    }
                    if(ini.files.putIfAbsent(resource,asset)!=null)continue;
                    Map<String,Object> row=Json.of("name",resource,"file",primary?path:ModConfig.relative(ini.root,asset),"exists",true);
                    TextureDiag.header(asset,row);
                    Integer old=rows.get(resource);
                    if(old==null)resources.add(row);
                    else resources.set(old,row);
                }catch(IllegalArgumentException e){log.append("texture-ini-resource ").append(resource).append("：").append(e.getMessage()).append('\n');}
            }
        }
        return ini;
    }

    private static String namespace(String source,String fallback) {
        for(String raw:source.split("\\R")){
            String line=raw.trim();
            if(line.startsWith("["))break;
            int eq=line.indexOf('=');
            if(eq>=0&&line.substring(0,eq).trim().equalsIgnoreCase("namespace"))return line.substring(eq+1).trim();
        }
        return fallback;
    }

    private String path(File file) { return ModConfig.relative(root,file).replace('/','\\'); }

    private void add(File file,StringBuilder log) throws Exception {
        if(sources.containsKey(file))return;
        String source=ModConfig.source(file);
        int size=source.getBytes(StandardCharsets.UTF_8).length;
        Json.check(size>0&&size<=1<<20&&sources.size()<MAX_FILES&&bytes+size<=MAX_BYTES,"纯贴图 INI 文件超过大小或数量上限");
        sources.put(file,source);
        bytes+=size;
        boolean include=false;
        for(String raw:source.split("\\R")){
            String line=raw.trim();
            if(line.startsWith("[")){include=lower(line).startsWith("[include");continue;}
            int eq=line.indexOf('=');
            if(!include||eq<0||!line.substring(0,eq).trim().equalsIgnoreCase("include"))continue;
            String value=line.substring(eq+1).replace("\"","").trim();
            File child;
            try {
                child=TextureDiag.resolve(root,file.getParentFile(),value);
                if(!child.isFile())child=TextureDiag.resolve(root,value);
            }catch(IllegalArgumentException e){
                log.append("texture-ini-include ").append(value).append("：").append(e.getMessage()).append('\n');
                continue;
            }
            if(child.isFile()&&lower(child.getName()).endsWith(".ini"))add(child,log);
            else log.append("texture-ini-include ").append(value).append("：找不到 INI\n");
        }
    }

    boolean hasGeometry() { return hasOverrides&&!buffers.isEmpty(); }

    void write(File dir,Map<String,Object> manifest,StringBuilder log) throws Exception {
        List<Object> includes=new ArrayList<>();
        int i=0;
        for(Map.Entry<File,String> source:sources.entrySet()){
            String file=i==0?"source.ini":"source-"+i+".ini";
            Files.write(new File(dir,file).toPath(),source.getValue().getBytes(StandardCharsets.UTF_8));
            if(i>0)includes.add(Json.of("file",file,"path",path(source.getKey())));
            i++;
        }
        manifest.put("gpuIni","source.ini");
        if(!includes.isEmpty())manifest.put("gpuIncludes",includes);
        if(!buffers.isEmpty()){
            List<Object> assets=new ArrayList<>();
            long bytes=0;
            Files.createDirectory(new File(dir,"buffers").toPath());
            for(Map.Entry<String,File> entry:buffers.entrySet()){
                File source=entry.getValue();
                long size=source.length();
                if(size<=0||size>(16L<<20)||bytes+size>(32L<<20)||assets.size()>=128){
                    log.append("INI 缓冲区超出导入预算或为空：").append(entry.getKey()).append('\n');
                    continue;
                }
                String file="buffers/"+assets.size()+".bin";
                File target=new File(dir,file);
                Files.copy(source.toPath(),target.toPath());
                Json.check(target.length()==size,"INI 缓冲区复制时发生变化："+source.getName());
                assets.add(Json.of("resource",entry.getKey(),"file",file,"bytes",size));
                bytes+=size;
            }
            if(!assets.isEmpty()){
                manifest.put("gpuBuffers",assets);
                log.append("Vulkan 原始 INI：保留 ").append(assets.size()).append(" 个独立缓冲区，共 ").append(bytes).append(" 字节\n");
            }
        }
    }
}
