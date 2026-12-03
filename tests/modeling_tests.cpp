#include "src/core/scene_tools.h"
#include "src/core/mesh_modeling.h"
#include <cassert>
#include <iostream>
static double Volume(const GameObject& o){auto m=Model::FromObject(o);double v=0;for(size_t i=0;i<m.Indices.size();i+=3)v+=Dot(Model::Point(m,m.Indices[i]),Cross(Model::Point(m,m.Indices[i+1]),Model::Point(m,m.Indices[i+2])))/6;return std::abs(v);}
static void TestInset() {
    StudioMesh original;
    original.Positions = {0,0,0, 1,0,0, 2,0,0, 0,1,0, 1,1,0, 2,1,0};
    original.Faces = {{0,1,4,3},{1,2,5,4}};
    original.FaceMaterials = {1,2};
    original.Seams = {Model::Edge(1,4)};
    for (size_t i = 0; i < original.Positions.size(); i += 3) {
        const float u = original.Positions[i] * .5f, v = original.Positions[i+1];
        original.UV.insert(original.UV.end(),{u,v});
        original.Colors.insert(original.Colors.end(),{u,v,1});
    }
    Model::Triangulate(original);
    auto inset = original;
    Model::InsetIndividual(inset,{0,1},.2);
    assert(inset.Faces.size()==10 && inset.Positions.size()/3==14);
    assert((inset.Faces[0]==std::vector<uint32_t>{6,7,8,9}));
    assert((inset.Faces[1]==std::vector<uint32_t>{10,11,12,13}));
    assert((inset.Faces[2]==std::vector<uint32_t>{0,1,7,6}));
    assert((inset.FaceMaterials==std::vector<uint32_t>{1,2,1,1,1,1,2,2,2,2}));
    assert(inset.Seams==original.Seams);
    assert(std::equal(original.Positions.begin(),original.Positions.end(),inset.Positions.begin()));
    assert(std::abs(inset.Positions[6*3]-.2f)<1e-6f);
    assert(std::abs(inset.Positions[6*3+1]-.2f)<1e-6f);
    assert(std::abs(inset.Positions[10*3]-1.2f)<1e-6f);
    assert(std::abs(inset.UV[6*2]-.1f)<1e-6f && std::abs(inset.UV[6*2+1]-.2f)<1e-6f);
    assert(std::abs(inset.Colors[6*3]-.1f)<1e-6f && std::abs(inset.Colors[6*3+1]-.2f)<1e-6f && inset.Colors[6*3+2]==1.f);
    double area = 0;
    for (size_t i = 0; i < inset.Indices.size(); i += 3) {
        const auto a=Model::Point(inset,inset.Indices[i]), b=Model::Point(inset,inset.Indices[i+1]), c=Model::Point(inset,inset.Indices[i+2]);
        const auto normal=Cross(Subtract(b,a),Subtract(c,a));
        assert(normal.z>0);
        area += double(normal.z)/2;
    }
    assert(std::abs(area-2.)<1e-6);
    GameObject roundtrip("Inset");
    Model::SetEditable(roundtrip,inset);
    auto restored=Model::Editable(roundtrip);
    assert(restored.Faces==inset.Faces && restored.Seams==inset.Seams &&
           restored.Positions==inset.Positions && restored.UV==inset.UV &&
           restored.Colors==inset.Colors && restored.FaceMaterials==inset.FaceMaterials);
    for (int kind=0;kind<6;++kind) {
        auto bad=original;
        if (kind==2) bad.Positions[4*3+2]=.1f; // Nonplanar.
        if (kind==3) { bad.Positions[4*3]=.25f; bad.Positions[4*3+1]=.25f; } // Concave.
        if (kind==5) bad.Faces[1]=std::vector<uint32_t>(257,0); // Work cap.
        const auto before=bad;
        bool rejected=false;
        try { Model::InsetIndividual(bad,{0,kind==4?2u:1u},kind==0?.5:kind==1?.8:.2); }
        catch (const std::runtime_error&) { rejected=true; }
        assert(rejected && before.Positions==bad.Positions && before.Faces==bad.Faces &&
               before.Indices==bad.Indices && before.UV==bad.UV && before.Colors==bad.Colors &&
               before.FaceMaterials==bad.FaceMaterials && before.Seams==bad.Seams);
    }
}
static void TestInsetRegion() {
    StudioMesh original;
    original.Positions={0,0,0, 1,0,0, 2,0,0, 0,1,0, 1,1,0, 2,1,0};
    original.Faces={{0,1,4,3},{1,2,5,4}};
    original.FaceMaterials={1,2};
    original.Seams={Model::Edge(0,1),Model::Edge(1,4)};
    for(size_t i=0;i<original.Positions.size();i+=3){
        const float u=original.Positions[i]*.5f,v=original.Positions[i+1];
        original.UV.insert(original.UV.end(),{u,v});
        original.Colors.insert(original.Colors.end(),{u,v,1});
    }
    Model::Triangulate(original);
    auto region=original;
    Model::InsetRegion(region,{0,1},.2);
    assert(region.Positions.size()/3==12 && region.Faces.size()==8);
    assert(region.Faces[0][1]==region.Faces[1][0]);
    assert(region.Faces[0][2]==region.Faces[1][3]);
    assert((region.FaceMaterials==std::vector<uint32_t>{1,2,1,2,2,2,1,1}));
    assert(std::count(region.Seams.begin(),region.Seams.end(),Model::Edge(0,1))==1);
    assert(std::count(region.Seams.begin(),region.Seams.end(),Model::Edge(1,4))==0);
    assert(std::count(region.Seams.begin(),region.Seams.end(),Model::Edge(region.Faces[0][1],region.Faces[0][2]))==1);
    assert(std::equal(original.Positions.begin(),original.Positions.end(),region.Positions.begin()));
    for(size_t i=6;i<12;++i){
        const auto v=Model::Point(region,uint32_t(i));
        assert(std::abs(region.UV[i*2]-.5f*v.x)<1e-6f && std::abs(region.UV[i*2+1]-v.y)<1e-6f);
        assert(std::abs(region.Colors[i*3]-.5f*v.x)<1e-6f && std::abs(region.Colors[i*3+1]-v.y)<1e-6f);
    }
    double area=0;
    for(size_t i=0;i<region.Indices.size();i+=3){
        auto a=Model::Point(region,region.Indices[i]), b=Model::Point(region,region.Indices[i+1]), c=Model::Point(region,region.Indices[i+2]);
        const float z=Cross(Subtract(b,a),Subtract(c,a)).z;
        assert(z>0);area+=z*.5;
    }
    assert(std::abs(area-2.)<1e-6);
    StudioMesh nonlinear;
    nonlinear.Positions={0,0,0, 1,0,0, 1,1,0, 0,1,0};
    nonlinear.Faces={{0,1,2,3}};
    nonlinear.UV={0,0, 1,0, 0,1, 0,1};
    Model::Triangulate(nonlinear);
    Model::InsetRegion(nonlinear,{0},.2);
    assert(std::abs(nonlinear.UV[8]-.2f)<1e-6f); // Original ear, not a diagonal fan.
    auto reversed=original;
    for(auto &face:reversed.Faces) std::reverse(face.begin(),face.end());
    Model::InsetRegion(reversed,{0,1},.2);
    assert(reversed.Faces.size()==8);
    auto rejects=[](StudioMesh input,const std::set<uint32_t>& selection,double width) {
        const auto before=input;
        bool rejected=false;
        try {Model::InsetRegion(input,selection,width);}
        catch(const std::runtime_error&){rejected=true;}
        assert(rejected && input.Positions==before.Positions && input.Indices==before.Indices &&
               input.Faces==before.Faces && input.UV==before.UV && input.Colors==before.Colors &&
               input.FaceMaterials==before.FaceMaterials && input.Seams==before.Seams);
    };
    rejects(original,{0,1},.5);
    auto tilted=original;tilted.Positions[5*3+2]=.2f;
    rejects(tilted,{0,1},.2);
    auto disconnected=original;disconnected.Faces[1]={1,2,5};
    rejects(disconnected,{0,1},.2);
    auto concave=original;concave.Positions[4*3+1]=.5f;
    rejects(concave,{0,1},.2);
    StudioMesh grid;
    for(uint32_t y=0;y<4;++y)
        for(uint32_t x=0;x<4;++x)grid.Positions.insert(grid.Positions.end(),{float(x),float(y),0.f});
    for(uint32_t y=0;y<3;++y)
        for(uint32_t x=0;x<3;++x){const uint32_t i=y*4+x;grid.Faces.push_back({i,i+1,i+5,i+4});}
    rejects(grid,{0,1,2,3,5,6,7,8},.2);
    auto center=grid;
    Model::InsetRegion(center,{0,1,2,3,4,5,6,7,8},.2);
    assert(center.Faces.size()==21 && center.Faces[4]==grid.Faces[4]); // Interior vertices stay put.
    std::cout << "PASS: connected inset, shared edge, material borders, UVs and invalid boundaries\n";
}
int main(){
    TestInset();
    TestInsetRegion();
    GameObject cube("Cube");auto mesh=Model::FromObject(cube);Model::Polygonize(mesh);assert(mesh.Faces.size()==6);Model::ToObject(cube,mesh);assert(std::abs(Volume(cube)-1)<1e-6);
    auto original=cube;StudioModifier array;array.Type=StudioModifier::Array;array.Offset[0]=2;Model::AddModifier(cube,array);assert(cube.Faces.size()==12&&cube.BaseMesh.Faces.size()==6);Model::ApplyModifiers(cube);assert(cube.Modifiers.empty());
    GameObject other("Other");other.Position[0]=.5f;auto u=Model::Boolean(original,other,0),d=Model::Boolean(original,other,1),i=Model::Boolean(original,other,2);assert(std::abs(Volume(u)-1.5)<1e-5&&std::abs(Volume(d)-.5)<1e-5&&std::abs(Volume(i)-.5)<1e-5);
    auto bevel=mesh;Model::Bevel(bevel,.1f);GameObject beveled("Beveled");Model::ToObject(beveled,bevel);std::cerr<<"bevel volume "<<Volume(beveled)<<"\n";assert(Volume(beveled)<1&&Volume(beveled)>.5);
    assert(std::abs(Volume(Model::Boolean(beveled,original,2))-Volume(beveled))<1e-5);
    auto extruded=mesh;Model::Extrude(extruded,{0},.4f);assert(extruded.Faces.size()==10);Model::Check(extruded);
    auto subdivided=mesh;Model::Subdivide(subdivided,1);assert(subdivided.Faces.size()==48);Model::Check(subdivided);
    bool failed=false;try{GameObject plane("Plane",MeshType::Plane);Model::Boolean(original,plane,0);}catch(const std::exception&){failed=true;}assert(failed);
    failed=false;try{auto invalid=mesh;invalid.Faces[0][0]=99999;Model::Check(invalid);}catch(const std::exception&){failed=true;}assert(failed);
    auto materialMesh=mesh;materialMesh.FaceMaterials.assign(materialMesh.Faces.size(),1);Model::Subdivide(materialMesh,1);assert(materialMesh.FaceMaterials.size()==materialMesh.Faces.size());for(auto material:materialMesh.FaceMaterials)assert(material==1);
    auto duplicate=mesh;uint32_t last=uint32_t(duplicate.Positions.size()/3);auto point=Model::Point(duplicate,0);duplicate.Positions.insert(duplicate.Positions.end(),{point.x,point.y,point.z});for(auto& v:duplicate.Faces[0])if(v==0)v=last;Model::Weld(duplicate,{0,last},.001f);assert(duplicate.Positions.size()==mesh.Positions.size());
    GameObject reflected=original;reflected.Scale[0]=-1;assert(std::abs(Volume(Model::Boolean(reflected,other,2))-.5)<1e-5);
    auto rejected=original;StudioModifier invalid;invalid.Count=-1;failed=false;try{Model::AddModifier(rejected,invalid);}catch(const std::exception&){failed=true;}assert(failed&&rejected.Modifiers.empty()&&rejected.Vertices==original.Vertices);
    // Reject invalid attributes and over-budget polygon output before triangulation.
    for (int kind = 0; kind < 4; ++kind) {
        auto bad = mesh;
        if (kind == 0) bad.Colors.assign(bad.Positions.size(), 2);
        if (kind == 1) {
            bad.Colors.assign(bad.Positions.size(), 1);
            bad.Colors[0] = std::numeric_limits<float>::quiet_NaN();
        }
        if (kind == 2) bad.UV.assign(bad.Positions.size() / 3 * 2, std::numeric_limits<float>::infinity());
        if (kind == 3) bad.Faces.assign(98, std::vector<uint32_t>(4096, 0));
        failed = false;
        try { Model::Check(bad); } catch (const std::runtime_error&) { failed = true; }
        assert(failed);
    }
    std::cout<<"PASS: polygon topology, modifier base preservation, closed bevel, extrude, Loop subdivision, CSG volumes and invalid input\n";
}
