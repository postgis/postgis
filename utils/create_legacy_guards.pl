#!/usr/bin/env perl
#
# PostGIS - Spatial Types for PostgreSQL
# http://postgis.net
#
# Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
#
# This is free software; you can redistribute it and/or modify it under
# the terms of the GNU General Public Licence. See the COPYING file.
#

use warnings;
use strict;
use Digest::MD5 qw(md5_hex);
use FindBin;
use lib $FindBin::Bin;
use PostGISSignatures qw(strip_default);

@ARGV == 1 && ($ARGV[0] eq '--install' || $ARGV[0] eq '--uninstall')
	or die "Usage: perl $0 --install|--uninstall < input.sql\n";

my $mode = $ARGV[0];

# MD5 hashes of whitespace-stripped lowercased stock PostGIS legacy SQL and
# PL/pgSQL prosrc bodies per function name across PostGIS 2.1..3.8.
my %STOCK_PROSRC_MD5S = (
	'addbbox' => [qw(e14628770cc31d496fffef44d244e87a)],
	'addpoint' => [qw(1dca71c16acd4e21b5a000149102e1a8 943a13073f6df8f6954591b212927c47)],
	'affine' => [qw(b1eefa4a0d8ec91e7845661c3bab11f8 d25097588181835c36e6b5ff942b7689 f2e7848e6a7638dde7bdb9d6a2f82f9f)],
	'area' => [qw(62ac50ccb0337f19c251b84eb1e28a19)],
	'area2d' => [qw(c1697501e4c65053f70d19d0faf3c741)],
	'asbinary' => [qw(0a71b6773b75fdc270d19532754cf69a 9921dc7e3691a397580b76673348931b)],
	'asewkb' => [qw(69907c4d2e59430ffe12e25406bd17d1 f6bcc7bdb80c1c548e350f52174556fc)],
	'asewkt' => [qw(19f3c3061b9901c1d7290b24e47cfb12)],
	'asgml' => [qw(6dc6f45c2b313985a1b89918698fe524 7192646c3b778411929ed457d3011e07 ad9efa1c07df0c7e34f6f564e2938d8c e77bd994ffb2df962f04645e4ace1001)],
	'ashexewkb' => [qw(09238954d593b6a8ed305e3ab68294aa e572d57ac1b9294d3c9b182b81e6acc8)],
	'askml' => [qw(4d0f86c84589eb7372b71987dbf1e2b0 54e5beab02f73cf1dc86489fd3d954ca 5635f9f18a4ee6436ecc0aac02f299a5 57d5cee82bc49a2c8d6cec0ebdaaa365 7f6a3dfad13bb7a602e7aedf365424d2 b49727499ae95d4e2f5a8b960e64e00f bec26b32b4b8c03b6d2a9ae32cd9856e cc0b1b4c30df34d1ed7b5f5a2208b368 e69d9c2d5dfa03477351ed41a41f6a0e)],
	'assvg' => [qw(1dcb1942a56905b5a0d2334ce2bc0cb5 863c19d4edadd5428db67d8fb2eb27e3 fc410e5842a715b8f3a53d1f698b461d)],
	'astext' => [qw(eab3f49ae1e745a46d7388eee3435078)],
	'azimuth' => [qw(471759750c651024e78c2a176d439a14)],
	'bdmpolyfromtext' => [qw(8baabfc6e0d3d002bdd6e76ebf3c2066 eec93861aab30664f63323837ed98df7)],
	'bdpolyfromtext' => [qw(43f6b0d068aba88307babe010ac23ef9 9ddb41635010bd465d490591cb7a5db1)],
	'boundary' => [qw(9638f33f4a546b4066f9498318ef8ab2)],
	'buffer' => [qw(55a862b6eb48d71ef244f30c3b03bda5 9d08bf0ec5942a0c24793ca2fde03b7b e1a8d3a1a8d10e45eb49cf07abc268a7)],
	'buildarea' => [qw(4566ba59cc1bdd6afcd3779241c8e422)],
	'centroid' => [qw(7caafaacfe450ce14998db70d7d23a38)],
	'collect' => [qw(90bd15fb6a8b4c0a5fcf1ecdf665e2bb)],
	'combine_bbox' => [qw(0ab8fd377a0e5dfac5ea7a8e38318b8d)],
	'contains' => [qw(77275ae0b7f92cade4a1af3bbd180844)],
	'convexhull' => [qw(54dc08e216efd2adfd9041fcc011ea32)],
	'crosses' => [qw(89bd0a14c5add6ce8f35feb88247633b)],
	'difference' => [qw(2463c05897bfde0d91cd1fb8a42ec93b)],
	'dimension' => [qw(0d30f00e3359ba61968c6f72e870d6ff)],
	'disjoint' => [qw(6584e2034e55cc978eac5b6f674cc7aa)],
	'distance' => [qw(47857d8f23340ba174b966cad0c22fff)],
	'distance_sphere' => [qw(5d27fe5dfe736890b522071733182882)],
	'distance_spheroid' => [qw(f4e28d1b7477c15d60564c4c040e58ec)],
	'dropbbox' => [qw(5826cb8932b8632d6a8cfc5952c002a2)],
	'dump' => [qw(1538455bc639c6cf3c4b8205b7580573)],
	'dumprings' => [qw(738766081e40fe43e02deefa1fed867f)],
	'endpoint' => [qw(0922e35c9126a105ab3172c95258770c)],
	'envelope' => [qw(ea4a7d426a7dfaf352c1f563cf0a7b93)],
	'estimated_extent' => [qw(8c4a526b3ae3944a2842028895367da5 9db42dde95a401b08ab84fe970f14eb8)],
	'expand' => [qw(dca7b40672ad769ac940ae825339f68f)],
	'exteriorring' => [qw(9ecc4cca1ac57e0fb4d2fb76710ae832)],
	'find_extent' => [qw(25f1ad6505fcb5220f02bdeeed4b0c04 5860f61f07fc4b46b7d3e103074505dc 5fa11c3b5e768a4d7b37abe78e3b8891 6b2c76beaab61fb1fb3daa9abb663c78)],
	'fix_geometry_columns' => [qw(f04d86105e6b4daf741662e1e1a5ff7e f44db17842b9142a6d82419de50f7353)],
	'force_2d' => [qw(876357a0b6d8ea5e85a4ccbd62aa189e)],
	'force_3d' => [qw(1970c744330f90c99cf6afd0a03eb8fd)],
	'force_3dm' => [qw(6a101bdce0c7f513469e1c44bfb03d63)],
	'force_3dz' => [qw(14f88125fb431076f21854b6738c4ca1)],
	'force_4d' => [qw(b8e17b0a25838c89044c4f83d53d6698)],
	'force_collection' => [qw(eb2d5c3a3f3446eed458efb31ea5e01c)],
	'forcerhr' => [qw(ecc180c6a1498270212bf579cd0e348e)],
	'geomcollfromtext' => [qw(6752cdeb58faacf3d98a5443eec95a15 6d716144c5d393ab1d8a897b6fc97618 a290ff5f09f3b13d7dea9ff73d5c507e d69d5f19152096d3316122d5d5f46ca3)],
	'geomcollfromwkb' => [qw(1369985d19bb9bc85165a4b46cacc9e2 2c1adca44423442d36a4b78947461cea 786eca2081a20c21cd952a2d95455d49 971360c4cae5d8bd4dacbbc624d4413b)],
	'geometryfromtext' => [qw(001e0242a491050c202e0463a6cfdef1 d561728e43d5ad575b26e50d049afa34)],
	'geometryn' => [qw(0a187e4533c3994dff32bd9e662992c1)],
	'geomfromtext' => [qw(25a075e55c9698b42c1dd25dbb6e6eb9 2ca4ecff6a960ab028025737f3932890 ac2557c73929748084d4ede74f0d43b6 c2731285cb437061eed22a7c6015ff4a)],
	'geomfromwkb' => [qw(b9af2d5d6247c6d4780f0b1504a85ebf d91726f857dd3cc223793457957d13b9 e417bdac76f31dec326c58d057fee6b0)],
	'geomunion' => [qw(d332fe07c08895202c2e5f037288de45)],
	'getbbox' => [qw(1ac4dcace60181e30e69324e36075bd8)],
	'getsrid' => [qw(7b43e1c37016729bdc50abb89e8f6edf)],
	'hasbbox' => [qw(43a155e7326e0b22b5d762c94ec1d233)],
	'interiorringn' => [qw(9d66919dc9248d1b8eafa7fefec5e800)],
	'intersection' => [qw(b7b0fad7967e222f216cd5d35bfb32d4)],
	'intersects' => [qw(637ab89533c3f2803f7aa15139d69c95)],
	'isclosed' => [qw(9a057fa90adba358e62292a2bd0efc93)],
	'isempty' => [qw(7b21aa84741fd401b7f75009488ec8b4)],
	'isring' => [qw(85c9bcada0822eeda3884a229d353e62)],
	'issimple' => [qw(07f5a489ca0c9b383a65698a813cd2fc)],
	'isvalid' => [qw(22204c19ca992c5f05624fb6a170ab32)],
	'length' => [qw(ab7d49e41065afa056259f0febfe6eab)],
	'length2d' => [qw(641022471d3c9c30be711e9a4d584aa4)],
	'length2d_spheroid' => [qw(a4b1b823094337c1662a34ce92fa89ac)],
	'length3d' => [qw(8b72e3eb92865c7655559a7646f9bfe7)],
	'length3d_spheroid' => [qw(802996bc5ad7c4b919b096f7f1db4ecc)],
	'length_spheroid' => [qw(eb3867c3ca43cc4356a82df05dfae946)],
	'line_interpolate_point' => [qw(bf55c9977809f1156420b29c46230bcf)],
	'line_locate_point' => [qw(5971713c8d04dd75d61b1985f5f5ba7f)],
	'line_substring' => [qw(cc63808cc49d582140789421cfeb27cf)],
	'linefrommultipoint' => [qw(3db64188f7cd50ea752652b39244335e)],
	'linefromtext' => [qw(0bbb4a18a192ae262156116994ff7b3d 34dddd58c69463ebea605f452d9090e8 8b78b4cdc9e3d481aa2ecd1a6c550be0 f4da9808c8d4d16f24fecf18c7286b0b)],
	'linefromwkb' => [qw(2e412ece01967499a09f9647e6ef91d1 496ea7ba4f514ca7bc62136cd1c2b485 669230e0a1c5ba88202332cb43c375f1 73e2882025df3804a5a19d2cf3564fae)],
	'linemerge' => [qw(e8d6e1d63f8f2bde6a5659eb1884dd22)],
	'linestringfromtext' => [qw(13fad780d2f26508725fe3825f384d38 1d9d85309ab666165c467ba761b827ed 27be3fe556a259119500303cd2d66c41 eddcdaac913726c083e42e8d75323c8f)],
	'linestringfromwkb' => [qw(496ea7ba4f514ca7bc62136cd1c2b485 6a53d20dcd1c1a0846ea1f9ecf876dc9 73e2882025df3804a5a19d2cf3564fae ada7e230964de4dca7a717131b8e0d60)],
	'locate_along_measure' => [qw(4586ab5073c9da27a125cc8fc597c68f 64151b494f03ed2f0c4ad2a0bf610c24 b16698b5ef33ce435e55bde6c3f90d6a)],
	'locate_between_measures' => [qw(34d5326ab2fdb2b99f0710e73fb82254 656b4eb298b227772fe327e62d8e6ae3)],
	'm' => [qw(5de2fdbdf7795e67258c7a46caa8765a)],
	'makebox2d' => [qw(b7792cfe75f407445cfe11bfb157360f)],
	'makebox3d' => [qw(6014104bb84fc8abafbd37641db2ce70)],
	'makeline' => [qw(a8c6c44ddf8f5f5f6d5bb64f302d5f9e)],
	'makeline_garray' => [qw(a9f70567750ba4047d63b779511c043c)],
	'makepoint' => [qw(7020b5d528ac961f57c10ec8026eff1b a5a9170f7704edfbe586686b6853b320 df2718dd00dcde77cd5204ed8298ea81)],
	'makepointm' => [qw(4debc77a7c1f4ad3746062a81ccb17f3)],
	'makepolygon' => [qw(19955a9e2db5d7689b2a263ce8543424 790bc66417e39f9bd92ff1a4329cc619)],
	'max_distance' => [qw(0b44d33f60a01053c8caef6035de154a)],
	'mem_size' => [qw(caa51da3413746c3db83063c7c3619e1)],
	'mlinefromtext' => [qw(30be549d1159a96777d5342d12eb82be 30ddcec1617eda63c36f0a6c1c7ab40b 44e39da339292e90330b5898aa821ede 9b0d41a4c5d5a54ea7a1aa295af9b74f)],
	'mlinefromwkb' => [qw(075f668844b10f6e0dab0cc5290a8bfd 430defdefb79f8909b4766614fade8e7 ab0b87010df645c45371096d43b4ef48 cfb505f4d3167f6c78d6dc6bdd4ced23)],
	'mpointfromtext' => [qw(6124673d358c757b12066ce18407edd7 acb494453a82b6c3f270b926a5b4d917 b90774818971dc6c3a1a717f610eb849 df7e8836842cc3f60dc3ca644f222e4d)],
	'mpointfromwkb' => [qw(005bc755fc5f7ed10198086d3a2c71e8 255c6e20f3eda318048d1cd6332c118e 290fb580ee7bc7f06723d041bbfa1d5c ab5a016d015584e246155ed353bfe5fa)],
	'mpolyfromtext' => [qw(33cbf0a7caa1880e582e529dce94a067 594d5ba6647c4585b9e8bb61065e8355 aad41b4d9a8e1725189a57a548d05e04 b76ed0b48c33b59a1bb1206c415884f9)],
	'mpolyfromwkb' => [qw(073edb825c96276329cace5047a5be3e 745ca01d73ffbff2ccd0b2edf2952db0 95c7c7baab103ce2c83e80cf9f2e5192 d1d92b0e9991a5d3c85c85889785c866)],
	'multi' => [qw(8036c491f78a241bf696f9bff13a7411)],
	'multilinefromwkb' => [qw(2d159a39dff37db0315eb272927ad7c4 430defdefb79f8909b4766614fade8e7 6425424b3ba4795cf5fa59ef858ebc48 cfb505f4d3167f6c78d6dc6bdd4ced23)],
	'multilinestringfromtext' => [qw(5632a2ee06e817240ad5fd1a87089f28 662cede585077f54843c74554b272bd7 6e3bc42adf3af4bed5d421a65f4ad6db 6f1002e1f142edfd94fd2978d2432149)],
	'multipointfromtext' => [qw(2c6661504070732081c7c50f7b771807 50691a43c23d527758bb27f3fb796f39 8b0c5c56db780683d8e8ffc47f33b514 be286dceef3b6e31db87b46ef8490bc5)],
	'multipointfromwkb' => [qw(005bc755fc5f7ed10198086d3a2c71e8 290fb580ee7bc7f06723d041bbfa1d5c 3fea8de337f53a69f3f76b1383a8c4f9 7cceea1a05efa24c86bb0aed9f201981)],
	'multipolyfromwkb' => [qw(745ca01d73ffbff2ccd0b2edf2952db0 95c7c7baab103ce2c83e80cf9f2e5192 cdadff12c52696f2e67caaaf9e9e631e d4ca52604695d6d12b6cdd6a8db5b0d5)],
	'multipolygonfromtext' => [qw(4e4762856adcad04caa6740138b0c055 763a1d53ccec2c335ca6accada4b08b7 c30098b5175b478feafb60becebadc5b d61d39114b6048ef98aa5e425e78d395)],
	'ndims' => [qw(88bab648ff41c7d8805abf493a7b6528)],
	'noop' => [qw(76beb815056b04ad5e32ba252da7b381)],
	'npoints' => [qw(96feb9471e1f4cbef6e89002a8dd051d)],
	'nrings' => [qw(29a860b3ba3faf4e4b1ef11021e269d5)],
	'numgeometries' => [qw(47442554bf2568fa1bdc6f4bacc4fb1c)],
	'numinteriorring' => [qw(42daedde7945fa03ab3f8bbe8422efcc)],
	'numinteriorrings' => [qw(5bcdbdeb686420fd4c9b6b940de84d5b)],
	'numpoints' => [qw(92c29d2a1e9e7034cc0fc2e9167b2db6)],
	'overlaps' => [qw(1aff372e3001834869564245d9f05126)],
	'perimeter2d' => [qw(814ad8b8b3abe2691301fb73f6f1981d)],
	'perimeter3d' => [qw(bbc1f83c650780c4510f586459812557)],
	'point_inside_circle' => [qw(73fbec0653ded1f54d5fd25379197787)],
	'pointfromtext' => [qw(10d68d0a90e9c4aeb6e06f9b2f6ef74a af12e9df2296eccc3eea9d90ebf10bd5 c9e9facc291354590830c9c3b6ee000b ffa1e3321cc3b6c8d1e4b32238f4719c)],
	'pointfromwkb' => [qw(0769fb1da2fe97a007cb97e933476fd6 7ec02a84404ef2ffb43583d43ddf1e2d b4140a041105b973b3fd7fb4cda89d39 c8c62f9877a9e16fd2e6aa80f6b81eb3)],
	'pointn' => [qw(398d7f9fe0742ce6a8fb3f4b802e0506)],
	'pointonsurface' => [qw(70dac1a0798747a02cd394e3f5206345)],
	'polyfromtext' => [qw(1cd9d26a33a6ebecb2cf8f3033bcf685 2242b1b4b9c06c06d881c17c09f19e64 a40be96a721ed4c4a6628ebcecb375b0 ea6310d9c878f9d70e901835054fb86d)],
	'polyfromwkb' => [qw(08736b33f26f298396fdb6c5be449603 4ce95b03394a16df2eda8109c74e1529 cb5afc9fa0662f995e8b6edbcd30b562 cf7a4d8169ac026df6e004412c7c1502)],
	'polygonfromtext' => [qw(b057d27b35d4395112f16687b1358abd bfd290dec4fe384150cbb4e238cad454 c8e1833ee308b120ab2aab4a62a78c75 ff5dcbb314de5117823f55e0956b0285)],
	'polygonfromwkb' => [qw(08736b33f26f298396fdb6c5be449603 4ce95b03394a16df2eda8109c74e1529 4db7ab9a1e07bdbe13556fa686e37082 bfa62cf3be112c070c1d87310fddea24)],
	'polygonize_garray' => [qw(21d9a8143be444d69e4904f09b89ca6c)],
	'probe_geometry_columns' => [qw(5f9cf25f8129ba2d5ce0fe47b52d5998 bcd58c9869172a76c446b47cad9f5db5)],
	'relate' => [qw(19a5557f25caaf5d567a0d23c8fa4b4a a0bed301a93113eb3e4aa7452690dede)],
	'removepoint' => [qw(7a1186ccb3136fbffd012c7ce5170c44)],
	'rename_geometry_table_constraints' => [qw(61256610572d1bafe390a1e5e5de5f93 c8a6e98e125c47cdc85a3cbbb89d8839)],
	'reverse' => [qw(3de50c82baea11a1fc64ed26217c79c8)],
	'rotate' => [qw(72ea51a0ef2f67029c036bcfa83ee97f ee515808f4e22aa026eef499b2d0026e)],
	'rotatex' => [qw(3f8d9b4b4b9bfdd89c3ec05c4a06c96f 7930844cb8dbc7df8c486f524c348f53)],
	'rotatey' => [qw(b70ec13124c0813c6c536f6306ad7225 bb59396420d49f1c13e730cb9f8f04e8)],
	'rotatez' => [qw(1f53e9e422c9ef5680b652e0c9040530 9f2410a449acedce844b2a935566aee7)],
	'scale' => [qw(0b3c85a472374ebb81d71f86b4a24df7 1feedc16fbc4b07c7cd67e741bd38960 54d0be20aca375217406398911f5f356 e1d68ce65e70404b9d815597dded175b)],
	'se_envelopesintersect' => [qw(51691e42c063b03c7b6552179f5c58d9 66daab4eee14574e53324236fb48b689)],
	'se_is3d' => [qw(99bbfe6cd56baa6c2ab9fa06fb0806ce ac3cc8d5a52fcf092eeb9c39be7ac7d8)],
	'se_ismeasured' => [qw(1312439ddbb51b3144b33fe5e09eae0a be435d16da45b9852c66238ccbbb73e1)],
	'se_locatealong' => [qw(21b17c80695ece8c07d3fdbde10b0506 a9c572e65b21f3fa3e399d05c136ad42)],
	'se_locatebetween' => [qw(24bbd9169bba68e0c4c7addc0bef6147 34d5326ab2fdb2b99f0710e73fb82254)],
	'se_m' => [qw(0c15f1f517880f9d1b80670e625287af)],
	'se_z' => [qw(482fdd4fd9d5cc072151efa039c9ef78)],
	'segmentize' => [qw(eda24e96284d51d837f4bdbfdc7dca12)],
	'setpoint' => [qw(7d43a91934e0a6fa59071e8efbc64064)],
	'setsrid' => [qw(7555af0f5a800573eb0b60da3214a770)],
	'shift_longitude' => [qw(2f475b0efbf49c3f7594b4af10866de0)],
	'simplify' => [qw(cdfc8dd067864e03b19fcc7d82fb502b)],
	'snaptogrid' => [qw(5e922f7c32acfcff7b1e0dec9ccba6e7 6bddc6bb906d4416578d0f1cc4f06da5 6ca2d55f9e47b723577143da73ad0a37 86b7280a74c43b16d48f018462434505 ae39c58220a5f5b9b2469b60aab66c6a e938902b5b0c60a837ac232bc5e53bdc)],
	'srid' => [qw(1403a7e2321afaea625855006cd7e24e)],
	'st_3dlength_spheroid' => [qw(32a17e5cf1247a5ddb0f9f5fc60518e1 88b8afcd54ab7e6c08cb1f2e4a820946)],
	'st_asbinary' => [qw(903c45cb410d1af7c422ed003bfeab36 c458ed3a49bd2cafd07130f17de027aa)],
	'st_asgeojson' => [qw(276d9c2b66a03d5df4d4fdb006f25e3f 696896496311fd76174ad21ac12b805c 85bb569d1f8aab678461bcf7a634a974 e43d3738b621761e836bc75a4745c2f3)],
	'st_askml' => [qw(2f516e3118d3947337d9b2e854bf6425 5d78085db8b6a541a896111247448b10 dc0b5518cf1ca2dfd86f22e47b06a2df)],
	'st_astext' => [qw(05481690729b7fde4db0d8bff20f10b3 1d5f8ff9a454ab4e803a59ebe8d3db17)],
	'st_box' => [qw(494d60ed64c0faa7969f135ff8616752)],
	'st_box2d' => [qw(f3e99afc475ecb22de4c4fbad7566e92)],
	'st_box3d' => [qw(4b959e1a443b93a18ee63c32038d8e4d)],
	'st_bytea' => [qw(47c2cd1cbe4cfd4381ad31ee7b3c64d5)],
	'st_combine_bbox' => [qw(80fcb8f304f80c566b22f984fb82715a d22c09fe82e8146e0f460705494dfd78)],
	'st_distance_sphere' => [qw(01f84cd3a82a038e8aeea03b9bd452f1 d2a691db027342f29b6dfa3b079852f2)],
	'st_distance_spheroid' => [qw(6ade543dda3f9cd3c89d0b1b06b381f2 b2fafd5806452ac9191b75a69d5bb256)],
	'st_estimated_extent' => [qw(15fa2758a08775f1d0154129029ea275 9d1f38b010490538dacabc4060e179e3 ab5dea950409469e822a2e59ac6ce254 f3f7e850ce2bb1e74a8261b15a08de65)],
	'st_find_extent' => [qw(150d581f5b7621b761e7ce1e007895c6 20da2ef71bb737b32a3b093598926f58 49aa807ba56bd4b9f3110c646cb19bdb 5b216c40841446785ced708a49ca414a)],
	'st_force_2d' => [qw(ebf6f79b7ddf1ba5f2cf653346a79800 f06c2061c5b90738a7bc6ba832183218)],
	'st_force_3d' => [qw(3a00cf7585d9e74f68a353a7274cf0df f787f0c7da7b88289e50e154642e22f5)],
	'st_force_3dm' => [qw(2faeebae2450ad3477f3e767605c99a3 887a6d5fc2752f7f70d7e97774b7945e)],
	'st_force_3dz' => [qw(7bb0145d27588fc6565061cfe31f1c00 accb6c89821c8aa457383344238a3a26)],
	'st_force_4d' => [qw(86f92c7c1528267534a11ea978ade805 f0d7c262fec8c8bb3480824f1eeb4bf9)],
	'st_force_collection' => [qw(7459b4820fe00e37298f2cb744046fbd a29fb25ca29a89a9f86c5c7d86c21c80)],
	'st_geometry' => [qw(d8a1ac4523ef6149457021933aa08649)],
	'st_geometry_cmp' => [qw(6b4bb8031b8baa6c49be86485e1a3819)],
	'st_geometry_eq' => [qw(5462daa1d3441e9fd73f119a89f77a4e)],
	'st_geometry_ge' => [qw(4279c25a82d5dae398e4aa6d95317ad9)],
	'st_geometry_gt' => [qw(1e9f99d0650db4a1644ee73439541501)],
	'st_geometry_le' => [qw(a017a120c3d7a296b1f4ceffc1279697)],
	'st_geometry_lt' => [qw(da2f5b3a65fe4955131e2c8c9419461e)],
	'st_length2d_spheroid' => [qw(928a244ad1cc4e0e212b287fc77985b5 99b2d7ec6c1ce6cfa1ad6d7d31194ba1)],
	'st_length3d' => [qw(2ffe93c6e42a3880bf5bc88344581f98)],
	'st_length_spheroid' => [qw(88b8afcd54ab7e6c08cb1f2e4a820946 f4de0c04395b40d8ddd409773824336d)],
	'st_length_spheroid3d' => [qw(ff7f710fd96be58d0047b28ed521985d)],
	'st_line_interpolate_point' => [qw(40ddb4ee93fd81a581cbf01153db7947 6b0a91d72695def26c59730b4b58a43e)],
	'st_line_locate_point' => [qw(d0868f4dc19ca4c37ec31a5cc5e032a3 f30b676b548c962e62d4e96556ada997)],
	'st_line_substring' => [qw(1fdd557bb096eff935f6e06766e035fc 271d11d431adf880efd9cfb9931c7f3c)],
	'st_locate_along_measure' => [qw(2a959e4d43b337e6eab0aaa6d6c0aab0 8ecc1c240c7f82999de773d6b286f83b)],
	'st_locate_between_measures' => [qw(0aded4e7710dbb371367a8e85b01b933 51507dbf1ace471266735ed122f0a571 8ecc1c240c7f82999de773d6b286f83b)],
	'st_makebox3d' => [qw(f13288d71b1b8a7f7ef2ca29d3d7ae91)],
	'st_makeline_garray' => [qw(ecae6c951c6ff761e9ce279a11576c1d)],
	'st_mem_size' => [qw(052a344c6c616adcee4c5db1016b3d35 5608ffad6a1e46730dadb33ae0e217cd)],
	'st_perimeter3d' => [qw(5455d017cf51bbd032a1bc82718effc9)],
	'st_point_inside_circle' => [qw(00624dae413d4dc68e861477ebdfbb10 39ad1a10dec1477156222fa5e4995b60)],
	'st_polygonize_garray' => [qw(94f28b681eee11690c30480ec63b22ef)],
	'st_shift_longitude' => [qw(22115d2ee8c6edec466f529379df7224 87da8a393e495eeabf8a7c2af303414f)],
	'st_text' => [qw(ff03243b72068afbee070801a5e187b4)],
	'st_unite_garray' => [qw(f7ab847e961776c3857cee8714a077c2)],
	'startpoint' => [qw(5004a55061cf14a5309bef7291f280ce)],
	'summary' => [qw(f2b9f807236b613f9d60fc625e82775b)],
	'symdifference' => [qw(93fa36cd16da933a482b3dda1134b71b)],
	'symmetricdifference' => [qw(f7697f6a3aec7385f3902ad4fb049a1f)],
	'touches' => [qw(6f9c3be2fc56fe8e95eeeb321fed3e6d)],
	'transform' => [qw(7bc66a3af51df643dd0f3e7cc03f7549)],
	'translate' => [qw(13f226a18e40eeca29ef182c73cd901d 2d34cecbb6a812bd4c46f0027ed763de b407cd62aea2102e0f9f1ce06845eefd c42033259a3d21a04edd9da85cdcd231)],
	'transscale' => [qw(3ec195a84548fea909f8fcea61250b29 ea16c86cb81087028ae6b6c305457c61)],
	'unite_garray' => [qw(1021a0cc432204c5584132bcbb93fc29)],
	'within' => [qw(3cae29aedf4eaf45332c28466f2aa732 ad3b38df2952aea5b1082406a9ebe9d7)],
	'x' => [qw(d7245c925c833f179f8e56d3f6ff4f71)],
	'xmax' => [qw(ba7449e46ee213e1bafd5340474440fe)],
	'xmin' => [qw(1e154c13b1309be437a2a47f6c377f82)],
	'y' => [qw(beea963a5cc503e3d47ee2cc2cb7f780)],
	'ymax' => [qw(d2b4424ff239e691f6b07274521f4a14)],
	'ymin' => [qw(64921dd7b292b7d92b8b759cf5196e95)],
	'z' => [qw(e205e8a9c366187cc8eb4abd38871aa9)],
	'zmax' => [qw(43afa9635eec60103d825c11a6394d20)],
	'zmflag' => [qw(f0d868b6a4e16f90de775ba259bacb45)],
	'zmin' => [qw(1eca704f63445d331298c12abf021933)],
);

# Per-aggregate stock catalog specs:
# [transfn_names_ref, finalfn_name_or_undef, transtype_names_ref]
my %STOCK_AGGREGATE_SPECS = (
	'extent' => [['st_combinebbox', 'st_combine_bbox'], 'box2d', ['box3d']],
	'makeline' => [['pgis_geometry_accum_transfn'], 'pgis_geometry_makeline_finalfn', ['internal', 'pgis_abs']],
	'extent3d' => [['combine_bbox'], undef, ['box3d']],
	'memcollect' => [['st_collect'], undef, ['geometry']],
	'memgeomunion' => [['geomunion'], undef, ['geometry']],
	'st_extent3d' => [['st_combinebbox', 'st_combine_bbox'], undef, ['box3d']],
);

sub extract_arg_types {
	my ($raw_args) = @_;
	my $no_def = strip_default($raw_args);
	my @types = ();
	for my $arg (split(/,/, $no_def)) {
		$arg =~ s/^\s+|\s+$//g;
		$arg =~ s/\s+/ /g;
		next if $arg eq '';
		if ($arg =~ /^\S+\s+(.+)$/) {
			$arg = $1;
		}
		push(@types, lc($arg));
	}
	return join(', ', @types);
}

sub sql_quote {
	my ($s) = @_;
	$s =~ s/'/''/g;
	return "'$s'";
}

sub extract_stmt_prosrc_md5 {
	my ($stmt) = @_;
	return undef unless $stmt =~ /LANGUAGE\s+'?(?:sql|plpgsql)'?/i;
	my $body;
	if ($stmt =~ /\bAS\s+\$\$(.*?)\$\$\s*LANGUAGE/is) {
		$body = $1;
	} elsif ($stmt =~ /\bAS\s+'((?:[^']|'')*)'\s*LANGUAGE/is) {
		$body = $1;
		$body =~ s/''/'/g;
	} else {
		return undef;
	}
	$body = lc($body);
	$body =~ s/\s+//g;
	return md5_hex($body);
}

sub agg_match_sql {
	my ($lc_name) = @_;
	my $spec = $STOCK_AGGREGATE_SPECS{$lc_name}
		or die "Unknown legacy aggregate '$lc_name' in $0\n";
	my ($trans_ref, $final_fn, $stype_ref) = @$spec;
	my $trans_list = join(', ', map { "'$_'" } @$trans_ref);
	my $final_cond = defined($final_fn)
		? "f.oid IS NOT NULL AND f.pronamespace OPERATOR(pg_catalog.=) existing_proc.pronamespace AND f.proname OPERATOR(pg_catalog.=) '$final_fn'::pg_catalog.name"
		: "a.aggfinalfn::pg_catalog.oid OPERATOR(pg_catalog.=) 0::pg_catalog.oid";
	my @stype_conds = ();
	for my $st (@$stype_ref) {
		if ($st eq 'internal') {
			push(@stype_conds, "(st.typnamespace OPERATOR(pg_catalog.=) 'pg_catalog'::pg_catalog.regnamespace::pg_catalog.oid AND st.typname OPERATOR(pg_catalog.=) 'internal'::pg_catalog.name)");
		} else {
			push(@stype_conds, "(st.typnamespace OPERATOR(pg_catalog.=) existing_proc.pronamespace AND st.typname OPERATOR(pg_catalog.=) '$st'::pg_catalog.name)");
		}
	}
	my $stype_cond = join(' OR ', @stype_conds);
	return <<SQL;
		IF EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS d
			JOIN pg_catalog.pg_extension AS e ON e.oid OPERATOR(pg_catalog.=) d.refobjid
			WHERE d.classid OPERATOR(pg_catalog.=) 'pg_catalog.pg_proc'::pg_catalog.regclass::pg_catalog.oid
			  AND d.objid OPERATOR(pg_catalog.=) existing_proc.oid
			  AND d.deptype OPERATOR(pg_catalog.=) 'e'::"char"
			  AND d.refclassid OPERATOR(pg_catalog.=) 'pg_catalog.pg_extension'::pg_catalog.regclass::pg_catalog.oid
			  AND e.extname OPERATOR(pg_catalog.=) 'postgis'::pg_catalog.name
		) THEN
			is_postgis := true;
		ELSIF existing_proc.prokind OPERATOR(pg_catalog.=) 'a'::"char" AND EXISTS (
			SELECT 1
			FROM pg_catalog.pg_aggregate AS a
			JOIN pg_catalog.pg_proc AS t ON t.oid OPERATOR(pg_catalog.=) a.aggtransfn::pg_catalog.oid
			JOIN pg_catalog.pg_type AS st ON st.oid OPERATOR(pg_catalog.=) a.aggtranstype
			LEFT JOIN pg_catalog.pg_proc AS f ON f.oid OPERATOR(pg_catalog.=) a.aggfinalfn::pg_catalog.oid
			WHERE a.aggfnoid::pg_catalog.oid OPERATOR(pg_catalog.=) existing_proc.oid
			  AND a.agginitval IS NULL
			  AND t.pronamespace OPERATOR(pg_catalog.=) existing_proc.pronamespace
			  AND t.proname OPERATOR(pg_catalog.=) ANY (ARRAY[$trans_list]::pg_catalog.name[])
			  AND ($final_cond)
			  AND ($stype_cond)
		) THEN
			is_postgis := true;
		END IF;
SQL
}

sub func_match_sql {
	my ($lc_name, $extra_md5) = @_;
	my %seen = ();
	my @md5s = ();
	for my $h (@{$STOCK_PROSRC_MD5S{$lc_name} || []}, defined($extra_md5) ? ($extra_md5) : ()) {
		next if $seen{$h}++;
		push(@md5s, $h);
	}
	my $sql_cond = '';
	if (@md5s) {
		my $md5_list = join(', ', map { "'$_'" } @md5s);
		$sql_cond = <<SQL;
			ELSIF existing_lang OPERATOR(pg_catalog.=) ANY (ARRAY['sql', 'plpgsql']::pg_catalog.name[])
			   AND pg_catalog.md5(pg_catalog.regexp_replace(pg_catalog.lower(existing_proc.prosrc), '[[:space:]]+', '', 'g'))
			       OPERATOR(pg_catalog.=) ANY (ARRAY[$md5_list]::pg_catalog.text[]) THEN
				is_postgis := true;
SQL
	}
	return <<SQL;
		IF EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS d
			JOIN pg_catalog.pg_extension AS e ON e.oid OPERATOR(pg_catalog.=) d.refobjid
			WHERE d.classid OPERATOR(pg_catalog.=) 'pg_catalog.pg_proc'::pg_catalog.regclass::pg_catalog.oid
			  AND d.objid OPERATOR(pg_catalog.=) existing_proc.oid
			  AND d.deptype OPERATOR(pg_catalog.=) 'e'::"char"
			  AND d.refclassid OPERATOR(pg_catalog.=) 'pg_catalog.pg_extension'::pg_catalog.regclass::pg_catalog.oid
			  AND e.extname OPERATOR(pg_catalog.=) 'postgis'::pg_catalog.name
		) THEN
			is_postgis := true;
		ELSIF existing_proc.prokind OPERATOR(pg_catalog.=) 'f'::"char" THEN
			SELECT l.lanname INTO existing_lang
			FROM pg_catalog.pg_language AS l
			WHERE l.oid OPERATOR(pg_catalog.=) existing_proc.prolang;
			IF existing_lang OPERATOR(pg_catalog.=) 'c'::pg_catalog.name
			   AND existing_proc.probin OPERATOR(pg_catalog.~~) '%postgis%'::pg_catalog.text THEN
				is_postgis := true;
$sql_cond			END IF;
		END IF;
SQL
}

sub is_postgis_cond_sql {
	my ($kind, $lc_name, $extra_md5) = @_;
	return agg_match_sql($lc_name) if $kind eq 'a';
	return func_match_sql($lc_name, $extra_md5);
}

sub postgis_schema_expr {
	return "(pg_catalog.current_schemas(false))[CASE WHEN pg_catalog.current_schema() OPERATOR(pg_catalog.=) 'pg_catalog'::pg_catalog.name THEN 2 ELSE 1 END]";
}

sub emit_install_guard {
	my ($kind, $name, $raw_args, $stmt) = @_;
	my $lc_name = lc($name);
	my $arg_types = extract_arg_types($raw_args);
	my $sig_fmt = sql_quote("%I.$lc_name($arg_types)");
	my $extra_md5 = ($kind eq 'f') ? extract_stmt_prosrc_md5($stmt) : undef;
	my $cond = is_postgis_cond_sql($kind, $lc_name, $extra_md5);
	my $schema_expr = postgis_schema_expr();
	$stmt =~ s/\s+$//;
	my ($create_prefix, $stmt_body) = ($stmt =~ /^\s*(CREATE\s+(?:OR\s+REPLACE\s+)?(?:FUNCTION|AGGREGATE)\s+)(.*)$/is)
		or die "Unexpected legacy DDL statement in $0: $stmt\n";
	my $create_prefix_fmt = sql_quote($create_prefix . '%I.');
	print <<SQL;
DO \$postgis_legacy\$
DECLARE
	postgis_schema name := $schema_expr;
	existing_proc pg_catalog.pg_proc;
	existing_lang name;
	is_postgis boolean := false;
BEGIN
	SELECT p.* INTO existing_proc
	FROM pg_catalog.pg_proc AS p
	WHERE p.oid OPERATOR(pg_catalog.=) pg_catalog.to_regprocedure(
		pg_catalog.format($sig_fmt, postgis_schema)
	)::pg_catalog.oid;
	IF existing_proc.oid IS NULL THEN
		is_postgis := true;
	ELSE
$cond	END IF;
	IF is_postgis THEN
		EXECUTE pg_catalog.concat(pg_catalog.format($create_prefix_fmt, postgis_schema), \$postgis_legacy_stmt\$$stmt_body
		\$postgis_legacy_stmt\$);
	ELSE
		RAISE NOTICE 'Preserving non-PostGIS object %', existing_proc.oid::pg_catalog.regprocedure;
	END IF;
END
\$postgis_legacy\$;
SQL
}

sub emit_uninstall_guard {
	my ($kind, $name, $raw_args) = @_;
	my $lc_name = lc($name);
	my $arg_types = extract_arg_types($raw_args);
	my $sig_fmt = sql_quote("%I.$lc_name($arg_types)");
	my $cond = is_postgis_cond_sql($kind, $lc_name, undef);
	my $schema_expr = postgis_schema_expr();
	my $drop_verb = ($kind eq 'a') ? 'DROP AGGREGATE' : 'DROP FUNCTION';
	print <<SQL;
DO \$postgis_legacy\$
DECLARE
	postgis_schema name := $schema_expr;
	existing_proc pg_catalog.pg_proc;
	existing_lang name;
	is_postgis boolean := false;
BEGIN
	SELECT p.* INTO existing_proc
	FROM pg_catalog.pg_proc AS p
	WHERE p.oid OPERATOR(pg_catalog.=) pg_catalog.to_regprocedure(
		pg_catalog.format($sig_fmt, postgis_schema)
	)::pg_catalog.oid;
	IF existing_proc.oid IS NOT NULL THEN
$cond		IF is_postgis THEN
			EXECUTE pg_catalog.format('$drop_verb %s', existing_proc.oid::pg_catalog.regprocedure);
		ELSE
			RAISE NOTICE 'Preserving non-PostGIS object %', existing_proc.oid::pg_catalog.regprocedure;
		END IF;
	END IF;
END
\$postgis_legacy\$;
SQL
}

if ($mode eq '--uninstall') {
	while (my $line = <STDIN>) {
		if ($line =~ /^DROP\s+FUNCTION\s+IF\s+EXISTS\s+([^\s(]+)\s*\(([^)]*)\)\s*;\s*$/i) {
			emit_uninstall_guard('f', $1, $2);
		} elsif ($line =~ /^DROP\s+AGGREGATE\s+IF\s+EXISTS\s+([^\s(]+)\s*\(([^)]*)\)\s*;\s*$/i) {
			emit_uninstall_guard('a', $1, $2);
		} else {
			print $line;
		}
	}
	exit 0;
}

# --install mode: state machine reading full SQL statements
my $stmt = '';
my $in_dollar = '';
my $in_single = 0;

sub update_quote_state {
	my ($line) = @_;
	my $len = length($line);
	for (my $i = 0; $i < $len; $i++) {
		my $ch = substr($line, $i, 1);
		if ($in_single) {
			if ($ch eq "'") {
				if ($i + 1 < $len && substr($line, $i + 1, 1) eq "'") {
					$i++;
				} else {
					$in_single = 0;
				}
			}
		} elsif ($in_dollar ne '') {
			my $dlen = length($in_dollar);
			if (substr($line, $i, $dlen) eq $in_dollar) {
				$in_dollar = '';
				$i += $dlen - 1;
			}
		} else {
			if ($ch eq '-' && substr($line, $i, 2) eq '--') {
				last;
			} elsif ($ch eq "'") {
				$in_single = 1;
			} elsif ($ch eq '$' && substr($line, $i) =~ /^(\$(?:[A-Za-z_][A-Za-z0-9_]*)?\$)/) {
				$in_dollar = $1;
				$i += length($in_dollar) - 1;
			}
		}
	}
}

while (my $line = <STDIN>) {
	if ($stmt eq '') {
		if ($line =~ /^\s*(?:--.*)?$/) {
			print $line;
			next;
		}
		if ($line !~ /^\s*CREATE\s+(?:OR\s+REPLACE\s+)?(?:FUNCTION|AGGREGATE)\b/i) {
			print $line;
			if ($line =~ /(\$(?:[A-Za-z_][A-Za-z0-9_]*)?\$)/) {
				update_quote_state($line);
				while ($in_dollar ne '' || $in_single || $line !~ /;\s*$/) {
					my $next = <STDIN>;
					last unless defined $next;
					print $next;
					update_quote_state($next);
					$line = $next;
				}
			}
			next;
		}
	}
	$stmt .= $line;
	update_quote_state($line);
	my $code_part = $line;
	$code_part =~ s/--.*$// if !$in_single && $in_dollar eq '';
	if (!$in_single && $in_dollar eq '' && $code_part =~ /;\s*$/) {
		if ($stmt =~ /^\s*CREATE\s+(?:OR\s+REPLACE\s+)?FUNCTION\s+([^\s(]+)\s*\(([^)]*)\)/is) {
			emit_install_guard('f', $1, $2, $stmt);
		} elsif ($stmt =~ /^\s*CREATE\s+(?:OR\s+REPLACE\s+)?AGGREGATE\s+([^\s(]+)\s*\(([^)]*)\)/is) {
			my ($agg_name, $agg_body) = ($1, $2);
			my $basetype = 'geometry';
			if ($agg_body =~ /\bbasetype\s*=\s*(\S+?)(?:,|$|\s)/i) {
				$basetype = lc($1);
			}
			emit_install_guard('a', $agg_name, $basetype, $stmt);
		} else {
			print $stmt;
		}
		$stmt = '';
	}
}
print $stmt if $stmt ne '';
