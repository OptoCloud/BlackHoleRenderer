// Shared botanical LOD traversal for software rasterization and Vulkan instances.
    void Plant(const GroveRaster::Plant& item,GroveRaster::Rows rows,
               TerrainRaster::Batch* batch=nullptr)
    {
        const auto& [treePtr,fade,left,last]=item;
        const auto& tree=*treePtr;
        using Species = Vegetation::Species;
        const V axis = tree.direction;
        const V root = axis*(world.radius+tree.baseKm);
        const V east = glm::normalize(V(axis.z,0,-axis.x)), north = glm::cross(axis,east);
        const double size = tree.heightKm*fade;
        const double phase = 2*pi*Vegetation::Unit(tree.id+9);
        const bool fir = tree.species == Species::Spruce, dry = tree.species == Species::Acacia;
        const V leaves = (fir ? V(0.022,0.066,0.035) : dry ? V(0.16,0.155,0.048) : V(0.066,0.153,0.033))
                       * (0.64+0.68*Vegetation::Unit(tree.id+8));
        const double pixels = size*focal/glm::length(root-eye);
        const double z=glm::dot(root+axis*(0.5*size)-eye,forward),radius=size*1.08;
        if (!batch && z>radius)
        {
            bool hidden = true;
            for (int j=rows.begin;j<rows.end && hidden;++j)
                for (int i=left;i<=last;++i)
                    if (depth[j*w+i]<=1/(z-radius)) { hidden=false; break; }
            if (hidden) return;
        }
        const auto& form = TreeForm::For(tree);
        const V ex = size*(east*std::cos(phase)+north*std::sin(phase));
        const V ez = size*(north*std::cos(phase)-east*std::sin(phase));
        auto point = [&](V p){ return root+ex*p.x+axis*(size*p.y)+ez*p.z; };
        const V bark = V(0.087,0.049,0.028)*(0.57+0.68*Vegetation::Unit(tree.id+5));
        auto camera=[&](V p,double t) {
            const V v=p-eye;
            return glm::vec4(glm::dot(v,right),glm::dot(v,up),glm::dot(v,forward),t);
        };
        auto stem = [&](V a,V b,double width,double taper=0.74) {
            const V tangent = b-a;
            const V edge = glm::cross(tangent,eye-a);
            const double len = glm::length(edge);
            if (len<1e-15) return;
            if (batch)
            {
                const double za=glm::dot(a-eye,forward),zb=glm::dot(b-eye,forward);
                if (std::max(za,zb)<-width) return;
                const double bound=std::max(za,zb)/focal;
                const V mid=(a+b)*0.5-eye;
                if (std::abs(glm::dot(mid,right))>0.5*(bound*w+std::abs(glm::dot(tangent,right)))+2*width ||
                    std::abs(glm::dot(mid,up))>0.5*(bound*h+std::abs(glm::dot(tangent,up)))+2*width) return;
                const double projected=width*focal/std::max(0.0001,std::min(za,zb));
                if (projected>=0.48)
                    batch->wood.push_back({camera(a,width),camera(b,width*taper),glm::vec4(bark,phase)});
                else
                    batch->cards.push_back({camera(a,width),camera(b,-1),glm::vec4(bark,0)});
                return;
            }
            const V side = edge/len;
            const double lit = 0.38*glm::dot(side,sun);
            const auto p = Project(a-width*side,bark*(0.79-lit)), q = Project(a+width*side,bark*(0.79+lit));
            const auto u = Project(b-width*0.74*side,bark*(0.79-lit)), v = Project(b+width*0.74*side,bark*(0.79+lit));
            Triangle(p,q,u,rows);
            Triangle(q,v,u,rows);
        };
        auto wood = [&](const auto& parts) {
            for (const auto& part : parts) stem(point(part.a),point(part.b),size*part.radius);
        };
        if (batch && pixels>32)
        {
            // Root buttresses follow the leaning leader down into the ground.
            const auto& foot=form.leader.front();
            const double flareLod=glm::smoothstep(2.,5.,pixels*foot.radius);
            if (flareLod>0)
            {
                for (int j=0;j<6;++j)
                {
                    const double angle=j*2*pi/6+0.32*Vegetation::Unit(tree.id+21+j);
                    const V dir(std::cos(angle),0,std::sin(angle));
                    const double reach=foot.radius*(3.1+2.7*Vegetation::Unit(tree.id+31+j));
                    const V join=glm::mix(foot.a,foot.b,(0.055-foot.a.y)/(foot.b.y-foot.a.y));
                    const V knee=dir*reach*0.44+V(0,0.009,0);
                    const double r=foot.radius*size*flareLod;
                    stem(point(join),point(knee),r*0.87,0.63);
                    stem(point(knee),point(dir*reach-V(0,0.014,0)),r*0.56,0.08);
                }
            }
            for (size_t i=0;i<form.leader.size();++i)
            {
                const auto& part=form.leader[i];
                const double next=i+1<form.leader.size() ? form.leader[i+1].radius : 0.;
                const double flare=i==0 ? 1.65 : 1.;
                stem(point(part.a),point(part.b),size*part.radius*flare,next/(part.radius*flare));
            }
        }
        else if (pixels>32) wood(form.leader);
        else if (pixels>6) stem(root-0.05*size*axis,point(form.leader.back().b),size*0.014);
        if (pixels>25) wood(form.limbs);
        if (pixels>76) wood(form.twigs);
        const double sz = glm::dot(sun,forward), backlit = std::max(0.,sz);
        const double sx = glm::dot(sun,right), sy = glm::dot(sun,up);
        // Depth-tested leaf clusters. The world positions stay fixed as
        // the camera moves. Subpixel shoots merge into their parent bough.
        auto foliage = [&](const TreeForm::Shoot& shoot,double scale,unsigned variant) {
            if (scale<=0) return;
            const V p = point(shoot.centre)-eye;
            const double distance = glm::dot(p,forward);
            if (distance<0.0001) return;
            const double zoom = focal/distance;
            const double x = w*0.5+zoom*glm::dot(p,right), y = h*0.5-zoom*glm::dot(p,up);
            const double rad = size*scale*shoot.radius;
            const double rx = zoom*rad;
            if (rx<0.19 || x+rx<0 || x-rx>=w) return;
            const double ry = rx*(dry ? 0.49 : fir ? 0.78 : 0.91);
            if (y+ry<0 || y-ry>=h) return;
            if (batch)
            {
                batch->cards.push_back({glm::vec4(x,y,rx,ry),glm::vec4(distance,rad,variant%16,0),
                                  glm::vec4(leaves*shoot.light,0)});
                return;
            }
            const int x0=std::max(0,int(x-rx)), x1=std::min(w-1,int(x+rx));
            const int y0=std::max(0,int(y-ry)), y1=std::min(h-1,int(y+ry));
            const V paint = leaves*shoot.light;
            for (int j=std::max(y0,rows.begin);j<=std::min(y1,rows.end-1);++j)
                for (int i=x0;i<=x1;++i)
                {
                    const double u=(i+0.5-x)/rx, v=(y-j-0.5)/ry;
                    const double r2=u*u+v*v;
                    if (r2>=1) continue;
                    const int k=j*w+i;
                    const double front = std::sqrt(1-r2);
                    const float inv = float(1/std::max(0.0001,distance-rad*front*0.6));
                    if (inv<=depth[k]) continue;
                    const double leaf = rx<1.35 ? 1. : TreeForm::Mask(u,v,variant);
                    if (leaf==0) continue;
                    const double diffuse = std::max(0.,sx*u+sy*v-sz*front);
                    const double light = 0.51+0.61*diffuse+0.28*backlit;
                    depth[k]=inv;
                    colour[k]=glm::vec3(paint*(light*leaf));
                    if (!waterDepth.empty()) waterDepth[k]=-1;
                }
        };
        // Cull whole boughs before visiting their children. The projected
        // radius controls refinement independently on either side of a tree.
        for (size_t i=0;i<form.clusters.size();++i)
        {
            const auto& group = form.clusters[i];
            const auto& bough = form.boughs[i];
            const V p = point(bough.centre)-eye;
            const double zc = glm::dot(p,forward), bound = group.bound*size;
            if (zc+bound<=0 || std::abs(glm::dot(p,right))>zc*w/(2*focal)+1.5*bound ||
                std::abs(glm::dot(p,up))>zc*h/(2*focal)+1.5*bound) continue;
            const double projected = focal*bough.radius*size/std::max(0.0001,zc-bound);
            const double middle = glm::smoothstep(1.7,4.3,projected);
            const unsigned variant = unsigned(tree.id+i);
            foliage(bough,std::sqrt(1-middle),variant);
            if (middle<=0) continue;
            for (size_t j=group.begin;j<group.end;++j)
            {
                const auto& shoot = form.sprays[j];
                const double fine = glm::smoothstep(3.4,8.,projected*shoot.radius/bough.radius);
                foliage(shoot,std::sqrt(middle*(1-(batch ? 1. : 0.94)*fine)),variant+unsigned(j));
                if (fine<=0) continue;
                const size_t first = j*TreeForm::leavesPerShoot;
                for (size_t k=first;k<first+TreeForm::leavesPerShoot;++k)
                {
                    const auto& leaf=form.leaves[k];
                    const double scale=std::sqrt(fine);
                    const auto key=variant+unsigned(k);
                    if (batch && projected*leaf.radius/bough.radius>2.1)
                    {
                        const V tip=point(leaf.centre);
                        const V rel=tip-eye;
                        const double depthKm=glm::dot(rel,forward);
                        const double span=leaf.radius*size*scale;
                        if (depthKm<=-span || std::abs(glm::dot(rel,right))>w*depthKm/(2*focal)+3*span ||
                            std::abs(glm::dot(rel,up))>h*depthKm/(2*focal)+3*span) continue;
                        const double px=span*focal/std::max(0.0001,depthKm);
                        // Stagger replacement across shoots, with a short
                        // overlap in projected size to avoid a whole-tree pop.
                        const double start=2.1+1.6*Vegetation::Unit(key);
                        const double blend=glm::smoothstep(start,start+1.4,px);
                        if (blend>0 && depthKm+span>0)
                        {
                            const V base=point(shoot.centre);
                            const double reach=span*std::sqrt(blend);
                            const double turn=phase+2.4*double(k%TreeForm::leavesPerShoot)+0.53*double(j%11);
                            batch->sprigs.push_back({camera(base,reach),camera(tip,-1),
                                glm::vec4(leaves*leaf.light,turn+(fir ? 128. : dry ? 64. : 0.))});
                            stem(base,tip,reach*0.048,0.25);
                        }
                        if (blend<1) foliage(leaf,scale*std::sqrt(1-blend),key);
                    }
                    else foliage(leaf,scale,key);
                }
            }
        }
    }
