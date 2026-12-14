import struct, sys
TYPES={0:'WorkingSet',1:'DataMask',2:'AlarmMask',3:'Container',4:'SoftKeyMask',5:'Key',6:'Button',7:'InputBoolean',8:'InputString',9:'InputNumber',10:'InputList',11:'OutputString',12:'OutputNumber',13:'Line',14:'Rectangle',15:'Ellipse',16:'Polygon',17:'Meter',18:'LinearBar',19:'ArchedBar',20:'Picture',21:'NumberVar',22:'StringVar',23:'FontAttr',24:'LineAttr',25:'FillAttr',26:'InputAttr',27:'ObjPointer',28:'Macro',30:'KeyGroup',37:'OutputList',38:'ExtInputAttr'}
def u8(b,o):return b[o]
def u16(b,o):return struct.unpack_from('<H',b,o)[0]
def u32(b,o):return struct.unpack_from('<I',b,o)[0]
def parse(b):
    """returns list of dict(id,type,start,end,children=[(id,x,y)],refs=[ids])"""
    o=0;objs=[]
    while o<len(b):
        s=o;oid=u16(b,o);t=b[o+2];p=o+3;ch=[];refs=[];info={}
        def objs6(p,n):
            for i in range(n):
                ch.append((u16(b,p),struct.unpack_from('<h',b,p+2)[0],struct.unpack_from('<h',b,p+4)[0]));p+=6
            return p
        if t==0:
            info=dict(bg=b[p],mask=u16(b,p+2));no,nm,nl=b[p+4],b[p+5],b[p+6];p+=7;p=objs6(p,no);p+=2*nm+2*nl
        elif t==1:
            info=dict(bg=b[p],skm=u16(b,p+1));no,nm=b[p+3],b[p+4];p+=5;p=objs6(p,no);p+=2*nm
        elif t==2:
            no,nm=b[p+5],b[p+6];p+=7;p=objs6(p,no);p+=2*nm
        elif t==3:
            info=dict(w=u16(b,p),h=u16(b,p+2),hidden=b[p+4]);no,nm=b[p+5],b[p+6];p+=7;p=objs6(p,no);p+=2*nm
        elif t==4:
            no,nm=b[p+1],b[p+2];p+=3
            for i in range(no):refs.append(u16(b,p));p+=2
            p+=2*nm
        elif t==5:
            info=dict(code=b[p+1]);no,nm=b[p+2],b[p+3];p+=4;p=objs6(p,no);p+=2*nm
        elif t==6:
            info=dict(w=u16(b,p),h=u16(b,p+2),code=b[p+6]);no,nm=b[p+8],b[p+9];p+=10;p=objs6(p,no);p+=2*nm
        elif t==7:
            refs=[u16(b,p+3),u16(b,p+5)];p+=9;nm=b[p];p+=1+2*nm
        elif t==8:
            refs=[u16(b,p+5),u16(b,p+7),u16(b,p+10)];l=b[p+13];p+=14+l+1;nm=b[p];p+=1+2*nm
        elif t==9:
            refs=[u16(b,p+5),u16(b,p+8)];p+=5+2+1+2+4+4+4+4+4+1+1+1+1;nm=b[p];p+=1+2*nm
        elif t==10:
            refs=[u16(b,p+4)];n=b[p+7];p+=9
            for i in range(n):refs.append(u16(b,p));p+=2
            nm=b[p-1-2*n] if False else None
            # layout: w2 h2 var2 val1 n1 opt1 nm1
            nm=b[s+3+9];p=s+3+10
            ch=[];refs=[u16(b,s+3+4)]
            for i in range(n):refs.append(u16(b,p));p+=2
            p+=2*nm
        elif t==11:
            info=dict(w=u16(b,p),h=u16(b,p+2),bg=b[p+4],font=u16(b,p+5),opt=b[p+7],var=u16(b,p+8),just=b[p+10]);l=u16(b,p+11);info['len']=l;info['text']=b[p+13:p+13+l].decode('latin1');refs=[info['font'],info['var']];p+=13+l;nm=b[p];p+=1+2*nm
        elif t==12:
            info=dict(w=u16(b,p),h=u16(b,p+2),font=u16(b,p+5),var=u16(b,p+8));refs=[info['font'],info['var']];p+=10+4+4+4+1+1+1;nm=b[p];p+=1+2*nm
        elif t==13:
            refs=[u16(b,p)];info=dict(w=u16(b,p+2),h=u16(b,p+4));p+=7;nm=b[p];p+=1+2*nm
        elif t==14:
            info=dict(line=u16(b,p),w=u16(b,p+2),h=u16(b,p+4),fill=u16(b,p+7));refs=[info['line'],info['fill']];p+=9;nm=b[p];p+=1+2*nm
        elif t==15:
            info=dict(line=u16(b,p),w=u16(b,p+2),h=u16(b,p+4),fill=u16(b,p+9));refs=[info['line'],info['fill']];p+=11;nm=b[p];p+=1+2*nm
        elif t==16:
            refs=[u16(b,p+4),u16(b,p+6)];n=b[p+9];p+=10;nm=b[p];p+=1+4*n+2*nm
        elif t==18:
            refs=[u16(b,p+10)];p+=18;nm=b[p];p+=1+2*nm
        elif t==20:
            info=dict(w=u16(b,p));l=u32(b,p+9);p+=13;nm=b[p];p+=1+l+2*nm
        elif t==21:p+=4
        elif t==22:l=u16(b,p);info=dict(len=l);p+=2+l
        elif t==23:p+=4;nm=b[p];p+=1+2*nm
        elif t==24:p+=4;nm=b[p];p+=1+2*nm
        elif t==25:refs=[u16(b,p+2)];p+=4;nm=b[p];p+=1+2*nm
        elif t==26:l=b[p+1];p+=2+l;nm=b[p];p+=1+2*nm
        elif t==27:refs=[u16(b,p)];p+=2
        elif t==28:l=u16(b,p);p+=2+l
        elif t==37:
            refs=[u16(b,p+4)];n=b[p+7];nm=b[p+8];p+=9
            for i in range(n):refs.append(u16(b,p));p+=2
            p+=2*nm
        else:
            raise Exception(f'unknown type {t} at {s} id {oid}')
        objs.append(dict(id=oid,type=t,start=s,end=p,children=ch,refs=refs,info=info));o=p
    return objs
if __name__=='__main__':
    b=open(sys.argv[1],'rb').read();objs=parse(b);byid={x['id']:x for x in objs}
    from collections import Counter
    print(len(objs),Counter(TYPES.get(x['type'],x['type']) for x in objs))
    def tree(i,d=0,x=0,y=0):
        o=byid[i];print('  '*d+f"{i} {TYPES.get(o['type'])} @({x},{y}) {o['info']}")
        for c,cx,cy in o['children']:tree(c,d+1,cx,cy)
    for r in sys.argv[2:]:tree(int(r))
