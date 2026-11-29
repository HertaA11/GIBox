package com.gibox.tool;

import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.util.*;

final class GpuTextures {
    static final int VERSION=1;
    static final int COLOR=0,NORMAL=1,EXACT=2,UI=3;
    private GpuTextures() {}

    static int use(String role) {
        if("diffuse".equals(role))return COLOR;
        if("normal".equals(role))return NORMAL;
        return EXACT;
    }

    private static int pngColor(byte[] input,int fallback) {
        if(input.length<8)return fallback;
        ByteBuffer png=ByteBuffer.wrap(input);
        if(png.getLong()!=0x89504e470d0a1a0aL)return fallback;
        int color=fallback;
        while(png.remaining()>=12){
            int length=png.getInt(),type=png.getInt();
            if(length<0||length>png.remaining()-4||type==0x49444154)break;
            if(type==0x73524742)return 2;
            if(type==0x67414d41&&length==4){
                int gamma=png.getInt(png.position());
                if(gamma==100000)color=1;
                else if(Math.abs(gamma-45455)<5)color=2;
            }
            png.position(png.position()+length+4);
        }
        return color;
    }

    static void write(File root,String key,Map<String,Object> row,ModelConverter.TextureDecoder decoder,
                      byte[] source,byte[] png,boolean linear,int color,int use,
                      boolean flip,boolean circle,float aspect,boolean preserveBc) throws Exception {
        final boolean dds=png==null;
        if(!dds&&color==0)color=pngColor(source,0);
        List<Object> variants=new ArrayList<>();
        if(dds&&preserveBc&&!flip&&!circle&&aspect==0){
            byte[] blocks=decoder.packDdsBlocks(source);
            append(root,key,row,variants,blocks,-1,color);
        }
        for(int mode=0;mode<(aspect>0?3:1);mode++){
            int fit=aspect>0?mode:-1;
            byte[] converted;
            try {
                converted=decoder.encodeGpu(dds?source:png,dds,linear,color,use,flip,circle,aspect,fit);
            }catch(IllegalArgumentException e){
                // The baseline decoder already validated the texture. An optional GPU encoding may be unavailable.
                continue;
            }
            append(root,key,row,variants,converted,fit,0);
        }
        if(!variants.isEmpty())row.put("gpu",variants);
    }

    private static void append(File dir,String key,Map<String,Object> row,List<Object> variants,byte[] result,int fit,int colorOverride) throws Exception {
        if(result==null)return;
        Json.check(result.length>=20,"GPU 贴图文件头无效");
        ByteBuffer head=ByteBuffer.wrap(result).order(ByteOrder.LITTLE_ENDIAN);
        int w=head.getInt(),h=head.getInt(),mips=head.getInt(),color=head.getInt(),format=head.getInt();
        if(colorOverride!=0&&(format<=3||format==8))color=colorOverride;
        Json.check(w>0&&h>0&&w<=8192&&h<=8192&&mips>0&&mips<=32-Integer.numberOfLeadingZeros(Math.max(w,h))&&
                   color>=0&&color<=2&&format>=0&&format<=10&&result.length==20+bytes(w,h,mips,format),"GPU 贴图数据不完整");
        if(format==0&&fit<0&&w==((Number)row.get("width")).intValue()&&h==((Number)row.get("height")).intValue()&&
           mips==(row.get("mips") instanceof Number?((Number)row.get("mips")).intValue():1)&&
           (ddColor(row.get("colorSpace"))==color||!row.containsKey("colorSpace"))&&
           !key.startsWith("ui-")){
            // The common RGBA fallback already stores these pixels.
            if(color!=0&&!row.containsKey("colorSpace"))row.put("colorSpace",row.containsKey("data")?(color==1?"linear":"srgb"):color);
            return;
        }
        String file="gpu/"+key+"-"+format+(fit<0?"":"-"+fit)+".bin";
        Files.createDirectories(new File(dir,"gpu").toPath());
        try(java.io.OutputStream out=Files.newOutputStream(new File(dir,file).toPath())){
            out.write(result,20,result.length-20);
        }
        Map<String,Object> spec=Json.of("file",file,"width",w,"height",h,"mips",mips,"colorSpace",color,"format",format);
        if(fit>=0)spec.put("fit",fit);
        variants.add(spec);
    }

    private static int ddColor(Object value) {
        if(value instanceof Number)return ((Number)value).intValue();
        return "linear".equals(value)?1:"srgb".equals(value)?2:0;
    }

    private static long bytes(int w,int h,int mips,int format) {
        int side=format==10?6:4;
        long result=0;
        for(int i=0;i<mips;i++,w=Math.max(1,w/2),h=Math.max(1,h/2)){
            result+=format==0?4L*w*h:(long)((w+side-1)/side)*((h+side-1)/side)*(format==1||format==4?8:16);
        }
        return result;
    }
}
