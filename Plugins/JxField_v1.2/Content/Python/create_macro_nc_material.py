"""Create only the masked macro NC material; never edits a map or user material."""
import unreal

def create_material():
    PATH='/JxField/Materials/M_MacroNcVolume'
    asset=unreal.load_asset(PATH)
    if asset is not None:
        unreal.MaterialEditingLibrary.recompile_material(asset)
        unreal.log('MACRO_NC_MATERIAL_READY '+PATH)
        return asset
    if asset is None:
        asset=unreal.AssetToolsHelpers.get_asset_tools().create_asset('M_MacroNcVolume','/JxField/Materials',unreal.Material,unreal.MaterialFactoryNew())
    lib=unreal.MaterialEditingLibrary
    lib.delete_all_material_expressions(asset)
    asset.set_editor_property('blend_mode',unreal.BlendMode.BLEND_ALPHA_COMPOSITE)
    asset.set_editor_property('shading_model',unreal.MaterialShadingModel.MSM_UNLIT)
    asset.set_editor_property('two_sided',True)
    custom=lib.create_material_expression(asset,unreal.MaterialExpressionCustom,0,0)
    custom.set_editor_property('output_type',unreal.CustomMaterialOutputType.CMOT_FLOAT4)
    custom.set_editor_property('include_file_paths',['/Plugin/JxField/MacroNcVolume.ush'])
    nodes=[]
    def inp(name,node,output=''):
        pin=unreal.CustomInput();pin.set_editor_property('input_name',name);nodes.append((pin,node,output))
    for name in ['TexA','TexB']:
        node=lib.create_material_expression(asset,unreal.MaterialExpressionTextureObjectParameter,-800,0)
        node.set_editor_property('parameter_name',name)
        # The engine default volume is only a compile-time fallback; the Actor binds runtime RG32 textures.
        tex=unreal.load_asset('/Engine/EngineResources/DefaultVolumeTexture')
        if tex is None:
            candidates=unreal.EditorAssetLibrary.list_assets('/JxField',recursive=True)
            tex=next((unreal.load_asset(p) for p in candidates if isinstance(unreal.load_asset(p),unreal.VolumeTexture)),None)
        if tex is None:raise RuntimeError('No default VolumeTexture found')
        node.set_editor_property('texture',tex);inp(name,node)
    for name,typ in [('Camera',unreal.MaterialExpressionCameraPositionWS),('Pixel',unreal.MaterialExpressionWorldPosition),('BoxCenter',unreal.MaterialExpressionObjectPositionWS),('BoxExtent',unreal.MaterialExpressionObjectBounds)]:
        inp(name,lib.create_material_expression(asset,typ,-600,0))
    for name,value in [('WorldCenterEcef',(0,0,0,0)),('BoundsMin',(0,0,0,0)),('BoundsMax',(1,1,11,0))]:
        node=lib.create_material_expression(asset,unreal.MaterialExpressionVectorParameter,-600,0);node.set_editor_property('parameter_name',name);node.set_editor_property('default_value',unreal.LinearColor(*value));inp(name,node)
    for name,value in [('UnrealPositionScaleInv',1),('StepNum',128),('Density',5),('LerpAlpha',0),('SliceAxis',3),('SliceValue',.5),('TotalOpacity',1),('ColorMin',0),('ColorMax',75)]:
        node=lib.create_material_expression(asset,unreal.MaterialExpressionScalarParameter,-600,0);node.set_editor_property('parameter_name',name);node.set_editor_property('default_value',value);inp(name,node)
    custom.set_editor_property('inputs',[p for p,n,o in nodes])
    for p,n,o in nodes:lib.connect_material_expressions(n,o,custom,str(p.get_editor_property('input_name')))
    custom.set_editor_property('code','return JxRenderMacroNc(TexA,TexASampler,TexB,TexBSampler,Camera,Pixel,BoxCenter,BoxExtent,WorldCenterEcef,BoundsMin,BoundsMax,UnrealPositionScaleInv,StepNum,Density,LerpAlpha,SliceAxis,SliceValue,TotalOpacity,ColorMin,ColorMax);')
    for channel,prop in [('RGB',unreal.MaterialProperty.MP_EMISSIVE_COLOR),('A',unreal.MaterialProperty.MP_OPACITY)]:
        mask=lib.create_material_expression(asset,unreal.MaterialExpressionComponentMask,300,0)
        for key in ['r','g','b','a']:mask.set_editor_property(key,key.upper() in channel)
        lib.connect_material_expressions(custom,'',mask,'');lib.connect_material_property(mask,'',prop)
    lib.recompile_material(asset)
    unreal.EditorAssetLibrary.save_loaded_asset(asset)
    unreal.log('MACRO_NC_MATERIAL_READY '+PATH)

create_material()
