#pragma once
#include "world/movement/PlayerPhysics.hpp"
#include "network/JavaBorderBounds.hpp"
#include <algorithm>
#include <array>
#include <numbers>
#include <cmath>
#include <vector>

namespace perlin::physics::java189 {
    constexpr double kEyeHeight = 1.62f;
    constexpr double kSneakEyeHeight = 1.54f;
    constexpr double kHeight = 1.8f;
    constexpr double kHalfWidth = 0.6f / 2.0;
    constexpr double kStep = 0.6f;
    struct Controls {
        float forward = 0, strafe = 0; // strafe positive to the right, as in Perlin's input system
        float speed = 0.1f, flySpeed = 0.05f;
        int jumpBoost = 0, depthStrider = 0;
        bool jump = false, sneak = false, sprint = false, flying = false, noClip = false, usingItem = false;
    };
    // Vanilla treats cells outside a world border as solid for an entity already inside it.
    // An entity teleported outside can still move back in.
    class BorderedWorld final : public World {
    public:
        BorderedWorld(const World& source,java::BorderBounds border,double x,double z):base(source),bounds(border),inside(border.Contains(x,z)){}
        BlockShape Query(int x,int y,int z)const override{return base.Query(x,y,z);}
        BlockShape CollisionQuery(int x,int y,int z)const override{
            if(inside&&!bounds.ContainsCell(x,z)){BlockShape s;s.isAir=false;s.boxes.push_back({0,0,0,1,1,1});return s;}
            return base.CollisionQuery(x,y,z);
        }
        bool CollisionChunkReady(int x,int z)const override{return base.CollisionChunkReady(x,z);}
        bool CollisionColumnPresent(int x,int z)const override{return base.CollisionColumnPresent(x,z);}
        bds::TerrainHeightLimits CollisionHeightLimits()const override{return base.CollisionHeightLimits();}
        const std::vector<Box>* CollisionEntityBoxes()const override{return base.CollisionEntityBoxes();}
    private:
        const World& base;java::BorderBounds bounds;bool inside;
    };
    inline Box Body(const State& s) {
        return {s.x-kHalfWidth,s.y,s.z-kHalfWidth,s.x+kHalfWidth,s.y+kHeight,s.z+kHalfWidth};
    }
    inline bool Intersects(const Box& a,const Box& b) {
        return a.x1>b.x0 && a.x0<b.x1 && a.y1>b.y0 && a.y0<b.y1 && a.z1>b.z0 && a.z0<b.z1;
    }
    inline Box Offset(const Box& b,double x,double y,double z) {
        return {b.x0+x,b.y0+y,b.z0+z,b.x1+x,b.y1+y,b.z1+z};
    }
    inline Box Expand(Box b,double x,double y,double z) {
        (x<0?b.x0:b.x1)+=x; (y<0?b.y0:b.y1)+=y; (z<0?b.z0:b.z1)+=z;return b;
    }
    // MathHelper 1.8 uses a 65536-entry table built from double-precision sine.
    inline const std::array<float,65536>& JavaSineTable(){
        static const auto table=[] {std::array<float,65536> a{};for(size_t i=0;i<a.size();++i)a[i]=static_cast<float>(std::sin(double(i)*std::numbers::pi*2.0/65536.0));return a;}();return table;
    }
    inline uint16_t TrigIndex(float n){if(!std::isfinite(n)||n>=2147483648.f||n<-2147483648.f)return 0;return static_cast<uint16_t>(static_cast<int32_t>(n));}
    inline float JavaSin(float rad){return JavaSineTable()[TrigIndex(rad*10430.378f)];}
    inline float JavaCos(float rad){return JavaSineTable()[TrigIndex(rad*10430.378f+16384.f)];}
    inline int Floor(double x) { return static_cast<int>(std::floor(x)); }
    inline std::vector<Box> Collision(const World& w,const Box& region) {
        std::vector<Box> boxes;
        for(int x=Floor(region.x0);x<=Floor(region.x1);++x)
            for(int z=Floor(region.z0);z<=Floor(region.z1);++z)
                for(int y=std::max(0,Floor(region.y0)-1);y<=std::min(255,Floor(region.y1));++y) {
                    auto shape=w.CollisionQuery(x,y,z);
                    auto shift=shape.OffsetAt(x,y,z);
                    for(const auto& box:shape.boxes) {
                        auto b=Offset(box,x+shift.x,y+shift.y,z+shift.z);
                        if(Intersects(region,b))boxes.push_back(b);
                    }
                }
        if(const auto* entities=w.CollisionEntityBoxes())for(const auto& b:*entities)if(Intersects(region,b))boxes.push_back(b);
        return boxes;
    }
    // Entity.applyEntityCollision in the original protocol-47 client uses a float
    // square root of the maximum horizontal separation, not Euclidean distance.
    inline void PushFromEntity(State& s,const Box& other){
        auto b=Body(s);b.x0-=double(.2f);b.x1+=double(.2f);b.z0-=double(.2f);b.z1+=double(.2f);
        if(!Intersects(b,other))return;
        double dx=(other.x0+other.x1)*.5-s.x,dz=(other.z0+other.z1)*.5-s.z;
        const double distance=std::max(std::abs(dx),std::abs(dz));
        if(distance<double(.01f))return;
        const double root=static_cast<float>(std::sqrt(distance));
        const double scale=std::min(1.0,1.0/root);
        dx/=root;dz/=root;dx*=scale;dz*=scale;
        s.vx-=dx*double(.05f);s.vz-=dz*double(.05f);
    }
    inline double Clip(const Box& obstacle,const Box& moving,double delta,int axis) {
        const double lo[3]={moving.x0,moving.y0,moving.z0},hi[3]={moving.x1,moving.y1,moving.z1};
        const double a[3]={obstacle.x0,obstacle.y0,obstacle.z0},b[3]={obstacle.x1,obstacle.y1,obstacle.z1};
        for(int i=0;i<3;i++)if(i!=axis && (hi[i]<=a[i] || lo[i]>=b[i]))return delta;
        if(delta>0 && hi[axis]<=a[axis])delta=std::min(delta,a[axis]-hi[axis]);
        if(delta<0 && lo[axis]>=b[axis])delta=std::max(delta,b[axis]-lo[axis]);
        return delta;
    }
    struct Travel { Box box;double x=0,y=0,z=0; };
    inline Travel Slide(Box box,double x,double y,double z,const std::vector<Box>& boxes) {
        for(const auto& b:boxes)y=Clip(b,box,y,1);box=Offset(box,0,y,0);
        for(const auto& b:boxes)x=Clip(b,box,x,0);box=Offset(box,x,0,0);
        for(const auto& b:boxes)z=Clip(b,box,z,2);box=Offset(box,0,0,z);
        return {box,x,y,z};
    }
    // Java 1.8 compares two possible step paths, including clearance over the swept horizontal box.
    inline Travel StepPath(Box original,double x,double z,const std::vector<Box>& boxes,bool swept) {
        double up=kStep;Box test=swept?Expand(original,x,0,z):original;
        for(const auto& b:boxes)up=Clip(b,test,up,1);
        Box box=Offset(original,0,up,0);
        for(const auto& b:boxes)x=Clip(b,box,x,0);box=Offset(box,x,0,0);
        for(const auto& b:boxes)z=Clip(b,box,z,2);box=Offset(box,0,0,z);
        double down=-up;for(const auto& b:boxes)down=Clip(b,box,down,1);
        box=Offset(box,0,down,0);return {box,x,up+down,z};
    }
    inline double HorizontalSq(const Travel& t){return t.x*t.x+t.z*t.z;}
    inline bool Supported(const World& w,const Box& b,double x,double z){return !Collision(w,Offset(b,x,-1,z)).empty();}
    inline double TowardsZero(double v,double step){return std::abs(v)<step?0.0:v>0?v-step:v+step;}
    inline void Move(State& s,const World& w,double x,double y,double z,bool sneak,bool noClip) {
        const Box original=Body(s);const bool wasGround=s.onGround;
        if(!noClip&&s.javaWebPending){s.javaWebPending=false;x*=.25;y*=.05000000074505806;z*=.25;s.vx=s.vy=s.vz=0;s.fallDistance=0;}
        if(noClip){s.x+=x;s.y+=y;s.z+=z;s.onGround=s.horizontalCollision=s.horizontalCollisionX=s.horizontalCollisionZ=s.verticalCollision=s.collision=false;s.hasBox=false;s.javaWebPending=false;return;}
        // Sneaking clips requested motion at a ledge rather than shortening the player.
        if(wasGround&&sneak) {
            while(x!=0&&!Supported(w,original,x,0))x=TowardsZero(x,0.05);
            while(z!=0&&!Supported(w,original,0,z))z=TowardsZero(z,0.05);
            while(x!=0&&z!=0&&!Supported(w,original,x,z)){x=TowardsZero(x,0.05);z=TowardsZero(z,0.05);}
        }
        auto boxes=Collision(w,Expand(original,x,y,z));
        Travel moved=Slide(original,x,y,z,boxes);
        bool stepGround=wasGround||(y<0&&moved.y!=y);
        if(stepGround&&(moved.x!=x||moved.z!=z)){
            auto candidates=Collision(w,Expand(original,x,kStep,z));
            auto a=StepPath(original,x,z,candidates,true),b=StepPath(original,x,z,candidates,false);
            auto best=HorizontalSq(a)>HorizontalSq(b)?a:b;
            if(HorizontalSq(best)>HorizontalSq(moved))moved=best;
        }
        s.x=(moved.box.x0+moved.box.x1)*0.5;s.y=moved.box.y0;s.z=(moved.box.z0+moved.box.z1)*0.5;
        s.horizontalCollisionX=x!=moved.x;s.horizontalCollisionZ=z!=moved.z;
        s.horizontalCollision=s.horizontalCollisionX||s.horizontalCollisionZ;s.verticalCollision=y!=moved.y;
        s.collision=s.horizontalCollision||s.verticalCollision;s.onGround=s.verticalCollision&&y<0;
        if(s.horizontalCollisionX)s.vx=0;if(s.horizontalCollisionZ)s.vz=0;
        if(s.verticalCollision){
            auto floor=w.Query(Floor(s.x),Floor(s.y-0.2),Floor(s.z));
            if(floor.isAir){auto below=w.Query(Floor(s.x),Floor(s.y-0.2)-1,Floor(s.z));if(std::ranges::any_of(below.boxes,[](const Box& b){return b.y1>1;}))floor=std::move(below);}
            if(s.onGround&&floor.surface==1&&!sneak)s.vy=-s.vy;
            else s.vy=0;
        }
        if(s.onGround)s.fallDistance=0;else if(moved.y<0)s.fallDistance-=static_cast<float>(moved.y);
        // Vanilla invokes block collision callbacks after moving. Web affects the next move;
        // soul sand and low-speed slime modify the current horizontal motion.
        const auto& b=moved.box;
        for(int xx=Floor(b.x0+.001);xx<=Floor(b.x1-.001);++xx)
            for(int zz=Floor(b.z0+.001);zz<=Floor(b.z1-.001);++zz)
                for(int yy=Floor(b.y0+.001);yy<=Floor(b.y1-.001);++yy){
                    auto shape=w.Query(xx,yy,zz);if(shape.web){s.javaWebPending=true;s.fallDistance=0;}
                    if(shape.speedFactor<1){s.vx*=shape.speedFactor;s.vz*=shape.speedFactor;}
                }
        const auto landed=w.Query(Floor(s.x),Floor(s.y-.2),Floor(s.z));
        if(landed.surface==1&&!sneak&&std::abs(s.vy)<.1){double factor=.4+std::abs(s.vy)*.2;s.vx*=factor;s.vz*=factor;}
        s.box=moved.box;s.hasBox=false;
    }
    struct Medium { bool water=false,lava=false,web=false,ladder=false; double flowX=0,flowY=0,flowZ=0; };
    struct Flow {double x=0,y=0,z=0;};
    inline Flow Normalize(Flow f){const double n=std::sqrt(f.x*f.x+f.y*f.y+f.z*f.z);return n<1e-4?Flow{}:Flow{f.x/n,f.y/n,f.z/n};}
    inline int WaterDecay(const BlockShape& b){return b.fluid==1?(b.fluidDepth>=8?0:b.fluidDepth):-1;}
    inline Flow WaterFlow(const World& w,int x,int y,int z,const BlockShape& cell){
        Flow result;constexpr int dirs[4][2]={{-1,0},{1,0},{0,-1},{0,1}};const int decay=WaterDecay(cell);bool fallingWall=false;
        for(const auto& d:dirs){const auto near=w.CollisionQuery(x+d[0],y,z+d[1]);int n=WaterDecay(near),delta=0;
            if(n<0&&near.Empty()){const auto below=w.CollisionQuery(x+d[0],y-1,z+d[1]);n=WaterDecay(below);if(n>=0)delta=n-(decay-8);}
            else if(n>=0)delta=n-decay;
            result.x+=d[0]*delta;result.z+=d[1]*delta;
            if(cell.fluidDepth>=8&&(!near.Empty()||!w.CollisionQuery(x+d[0],y+1,z+d[1]).Empty()))fallingWall=true;
        }
        if(fallingWall){result=Normalize(result);result.y-=6;}
        return Normalize(result);
    }
    inline bool HasLiquid(const World& w,const Box& b){
        for(int x=Floor(b.x0);x<=Floor(b.x1);++x)for(int z=Floor(b.z0);z<=Floor(b.z1);++z)
            for(int y=Floor(b.y0);y<=Floor(b.y1);++y)if(w.CollisionQuery(x,y,z).fluid)return true;
        return false;
    }
    inline Medium Sense(const World& w,const State& s) {
        Medium m;const Box body=Body(s);const Box water{body.x0+.001,body.y0+.401,body.z0+.001,body.x1-.001,body.y1-.401,body.z1-.001};
        const Box lava{body.x0+.1,body.y0+.4,body.z0+.1,body.x1-.1,body.y1-.4,body.z1-.1};
        for(int x=Floor(body.x0+.001);x<=Floor(body.x1-.001);++x)
            for(int z=Floor(body.z0+.001);z<=Floor(body.z1-.001);++z)
                for(int y=Floor(body.y0+.001);y<=Floor(body.y1-.001);++y){
                    const auto shape=w.CollisionQuery(x,y,z);m.web|=shape.web;
                    if(shape.fluid==1||shape.fluid==2){
                        const double top=y+1.0-(shape.fluidDepth<8?(shape.fluidDepth+1)/9.0:1.0/9.0);
                        if(shape.fluid==1&&Intersects(water,{double(x),double(y),double(z),x+1.,top,z+1.})){m.water=true;auto f=WaterFlow(w,x,y,z,shape);m.flowX+=f.x;m.flowY+=f.y;m.flowZ+=f.z;}
                        if(shape.fluid==2&&Intersects(lava,{double(x),double(y),double(z),x+1.,y+1.,z+1.}))m.lava=true;
                    }
                }
        m.ladder=w.CollisionQuery(Floor(s.x),Floor(s.y),Floor(s.z)).climbable;return m;
    }
    inline float Friction(const World& w,const State& s) {
        if(!s.onGround)return 0.91f;
        auto block=w.Query(Floor(s.x),Floor(s.y-1.0),Floor(s.z));
        return (block.surface==1?0.8f:std::clamp(block.friction,0.1f,1.0f))*0.91f;
    }
    inline void Accelerate(State& s,float forward,float right,float amount) {
        float length=forward*forward+right*right;if(length<1e-4f)return;
        length=std::max(1.0f,std::sqrt(length));forward*=amount/length;right*=amount/length;
        const float yaw=s.yaw*0.017453292f;
        const float sn=JavaSin(yaw),cs=JavaCos(yaw);
        s.vx+=-right*cs-forward*sn;s.vz+=forward*cs-right*sn;
    }
    inline bool Tick(State& s,const Controls& c,const World& w) {
        s.collisionHeight=kHeight;s.crawling=s.swimming=s.gliding=s.spinAttack=false;
        auto medium=Sense(w,s);if(medium.water&&!c.flying){auto flow=Normalize({medium.flowX,medium.flowY,medium.flowZ});s.vx+=flow.x*.014;s.vy+=flow.y*.014;s.vz+=flow.z*.014;}s.inWater=medium.water;s.inLava=medium.lava;s.onClimbable=medium.ladder;
        if(std::abs(s.vx)<0.005)s.vx=0;if(std::abs(s.vy)<0.005)s.vy=0;if(std::abs(s.vz)<0.005)s.vz=0;
        if(s.jumpDelay>0)--s.jumpDelay;
        bool jumped=false;
        if(!c.flying&&c.jump){
            if(medium.water||medium.lava)s.vy+=0.04f;
            else if(s.onGround&&s.jumpDelay==0){s.vy=0.42f;if(c.jumpBoost)s.vy+=0.1f*c.jumpBoost;s.jumpDelay=10;jumped=true;
                if(c.sprint){const float yaw=s.yaw*0.017453292f;s.vx-=JavaSin(yaw)*0.2f;s.vz+=JavaCos(yaw)*0.2f;}}
        }else if(!c.jump)s.jumpDelay=0;
        float forward=c.forward,right=c.strafe;
        if(c.sneak){forward*=0.3f;right*=0.3f;}
        if(c.usingItem){forward*=0.2f;right*=0.2f;}
        forward*=.98f;right*=.98f;
        if(c.flying){
            const double oldY=s.vy+(c.jump?3.0f*c.flySpeed:0.0f)-(c.sneak?3.0f*c.flySpeed:0.0f);
            const float friction=Friction(w,s);
            Accelerate(s,forward,right,s.onGround?c.speed*(0.16277136f/(friction*friction*friction)):c.flySpeed*(c.sprint?2.0f:1.0f));
            s.vy=oldY;Move(s,w,s.vx,s.vy,s.vz,c.sneak&&!c.noClip,c.noClip);
            s.vy=oldY*0.6;s.vx*=friction;s.vz*=friction;s.fallDistance=0;return false;
        }
        const double startY=s.y;
        if(medium.water||medium.lava){
            float friction=medium.water?0.8f:0.5f,accel=0.02f;
            if(medium.water){float depth=static_cast<float>(std::clamp(c.depthStrider,0,3));if(!s.onGround)depth*=0.5f;friction+=(0.54600006f-friction)*depth/3.0f;accel+=(c.speed-accel)*depth/3.0f;}
            Accelerate(s,forward,right,accel);
            Move(s,w,s.vx,s.vy,s.vz,c.sneak,false);s.vx*=friction;s.vz*=friction;s.vy*=medium.water?static_cast<double>(0.8f):0.5;s.vy-=0.02;
            if(s.horizontalCollision){auto exit=Offset(Body(s),s.vx,s.vy+double(.6f)-s.y+startY,s.vz);if(Collision(w,exit).empty()&&!HasLiquid(w,exit))s.vy=.3f;}
            return jumped;
        }
        const float friction=Friction(w,s);
        Accelerate(s,forward,right,s.onGround?c.speed*(0.16277136f/(friction*friction*friction)):0.02f*(c.sprint?1.3f:1.0f));
        if(medium.ladder){s.vx=std::clamp(s.vx,-double(.15f),double(.15f));s.vz=std::clamp(s.vz,-double(.15f),double(.15f));s.vy=std::max(s.vy,-0.15);if(c.sneak&&s.vy<0)s.vy=0;s.fallDistance=0;}
        double x=s.vx,y=s.vy,z=s.vz;
        Move(s,w,x,y,z,c.sneak,false);
        if(s.horizontalCollision&&w.CollisionQuery(Floor(s.x),Floor(s.y),Floor(s.z)).climbable)s.vy=0.2;
        s.vy=(s.vy-0.08)*0.98f;s.vx*=friction;s.vz*=friction;
        return jumped;
    }
}
