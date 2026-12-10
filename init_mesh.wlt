%HOLOENGINE 1
%RENDERHOLOENGINE tag || 2026 Pro

MeshRegion[{{0, 0}, {1, 0}, {2, 1/2}, {2, -1/2}}, {Line[{1, 2}], 
  Line[{2, 3}], Line[{3, 4}], Line[{4, 2}]}]

[ScriptCapitalR] =  MeshRegion[{{0, 0, 0}, {0, 0, 1}, {0, -1, 0}, {1, 0, 0}, {0, 1,  0}}, 
{Triangle[{1, 2, 3}], Triangle[{1, 2, 4}], 
    Triangle[{1, 2, 5}]}]; 
    DelaunayMesh[RandomReal[1, {50, 3}]]

MeshRegion[{{0}, {1}, {2}, {3}}, {Line[{1, 2}], Line[{3, 4}]}]
