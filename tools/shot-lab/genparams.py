import re,sys
h=open(sys.argv[1]).read()
b=h[h.index('struct shot_settings'):h.index('static shot_settings pan(')]
names=re.findall(r'^\s*(?:float|int|double|bool)\s+(\w+)\s*=',b,re.M)
o='static bool set_shot_param(x70::shot_settings &s, const std::string &k, float v)\n{\n'
for n in names: o+='\tif (k == "%s") { s.%s = (decltype(s.%s))v; return true; }\n'%(n,n,n)
o+='\treturn false;\n}\n';open('shotsim-params.inc','w').write(o);print(len(names),'settings')
